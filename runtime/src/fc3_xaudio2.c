/*
 * fc3_xaudio2.c - Clean-room 32-bit XAudio2.7 COM + stereo software mixer for Far Cry 3.
 *
 * Dunia 2 (Wwise) creates CLSID_XAudio2 ({5A508685-A254-4FBA-9B82-9A24B00306AF}) via
 * CoCreateInstance and drives its audio engine from XAudio2 processing-pass & buffer-end
 * callbacks. Mixed 48 kHz stereo float frames flow into a lock-protected ring buffer that
 * ac_dsound.c pulls directly inside its AAudio callback (zero JIT calls on the audio thread).
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include "tmcom.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern void ac_dsound_ensure_started(void);
extern void tm_thread_attach_worker(uint32_t stack_size);
extern int  tm_parallel_jit_enabled(void);

#define XA_RATE        48000
#define XA_MAX_VOICES  128
#define XA_MAX_BUFS    64
#define XA_MAX_ENG_CBS 8
#define XA_RING_FRAMES 16384  /* power of two (~341 ms stereo float ring) */
#define XA_RING_MASK   (XA_RING_FRAMES - 1)
#define XA_QUANTUM     256    /* 5.33 ms per Wwise/XAudio2 pass */
#define XA_TARGET_Q    3072   /* ~64 ms target buffer ahead of AAudio */

typedef struct {
    uint32_t data_va;
    uint32_t bytes;
    uint32_t flags;
    uint32_t play_begin, play_len;
    uint32_t loop_begin, loop_len, loop_count;
    uint32_t context;
} xa_buf_t;

typedef struct {
    int used, kind;           /* 1 = source, 2 = submix, 3 = master */
    int playing;
    int channels, sample_rate, bits_per_sample, is_float;
    float volume;
    float freq_ratio;
    float gain_l, gain_r;
    uint32_t callback;
    uint64_t samples_played;
    xa_buf_t q[XA_MAX_BUFS];
    int qh, qn;
    double cur_pos;
    uint32_t loops_left;
} xa_voice_t;

static pthread_mutex_t g_xamu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_ring_mu = PTHREAD_MUTEX_INITIALIZER;
static xa_voice_t g_voices[XA_MAX_VOICES];
static uint32_t g_eng_cbs[XA_MAX_ENG_CBS];
static int g_eng_cb_n;
static volatile int g_xa_running;
static int g_xa_worker_started;

static float g_ring[XA_RING_FRAMES * 2];
static uint32_t g_ring_r, g_ring_w;

static tm_com_class c_xa2, c_xa_master, c_xa_submix, c_xa_source;

static float u32_to_f32(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f32_to_u32(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static uint32_t ring_queued(void) {
    pthread_mutex_lock(&g_ring_mu);
    uint32_t q = g_ring_w - g_ring_r;
    pthread_mutex_unlock(&g_ring_mu);
    return q;
}

static void ring_push(const float *frames, uint32_t n) {
    pthread_mutex_lock(&g_ring_mu);
    uint32_t free_sp = XA_RING_FRAMES - (g_ring_w - g_ring_r);
    if (n > free_sp) n = free_sp;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t idx = (g_ring_w + i) & XA_RING_MASK;
        g_ring[idx * 2 + 0] = frames[i * 2 + 0];
        g_ring[idx * 2 + 1] = frames[i * 2 + 1];
    }
    g_ring_w += n;
    pthread_mutex_unlock(&g_ring_mu);
}

/* Called on AAudio real-time thread from ac_dsound.c::mix() — never touches JIT or guest code. */
void fc3_xaudio2_mix(float *out, uint32_t frames) {
    pthread_mutex_lock(&g_ring_mu);
    uint32_t avail = g_ring_w - g_ring_r;
    uint32_t take = frames < avail ? frames : avail;
    for (uint32_t i = 0; i < take; i++) {
        uint32_t idx = (g_ring_r + i) & XA_RING_MASK;
        out[i * 2 + 0] += g_ring[idx * 2 + 0];
        out[i * 2 + 1] += g_ring[idx * 2 + 1];
    }
    g_ring_r += take;
    pthread_mutex_unlock(&g_ring_mu);
}

static float xa_read_sample(const xa_voice_t *v, const uint8_t *d, uint32_t bytes, uint32_t frame, int ch) {
    int nc = v->channels > 0 ? v->channels : 1;
    if (ch >= nc) ch = nc - 1;
    if (v->is_float && v->bits_per_sample == 32) {
        size_t off = ((size_t)frame * (size_t)nc + (size_t)ch) * 4u;
        if (off + 4u > bytes) return 0.0f;
        float s; memcpy(&s, d + off, 4); return s;
    }
    if (v->bits_per_sample == 16) {
        size_t off = ((size_t)frame * (size_t)nc + (size_t)ch) * 2u;
        if (off + 2u > bytes) return 0.0f;
        int16_t s; memcpy(&s, d + off, 2); return (float)s * (1.0f / 32768.0f);
    }
    if (v->bits_per_sample == 8) {
        size_t off = (size_t)frame * (size_t)nc + (size_t)ch;
        if (off >= bytes) return 0.0f;
        return ((float)d[off] - 128.0f) * (1.0f / 128.0f);
    }
    return 0.0f;
}

static void xa_call_cb1(uint32_t cb_va, int slot) {
    if (cb_va < 0x10000u || cb_va >= 0xF0000000u) return;
    uint32_t vt = rd32(cb_va);
    if (vt < 0x10000u || vt >= 0xF0000000u) return;
    uint32_t fn = rd32(vt + (uint32_t)slot * 4u);
    if (fn < 0x10000u || fn >= 0xF0000000u) return;
    int need_lock = !tm_parallel_jit_enabled();
    if (need_lock) tm_machine_lock();
    g_ecx = cb_va;
    tm_call_guest(fn, 1, cb_va);
    if (need_lock) tm_machine_unlock();
}

static void xa_call_cb2(uint32_t cb_va, int slot, uint32_t arg1) {
    if (cb_va < 0x10000u || cb_va >= 0xF0000000u) return;
    uint32_t vt = rd32(cb_va);
    if (vt < 0x10000u || vt >= 0xF0000000u) return;
    uint32_t fn = rd32(vt + (uint32_t)slot * 4u);
    if (fn < 0x10000u || fn >= 0xF0000000u) return;
    int need_lock = !tm_parallel_jit_enabled();
    if (need_lock) tm_machine_lock();
    g_ecx = cb_va;
    tm_call_guest(fn, 2, cb_va, arg1);
    if (need_lock) tm_machine_unlock();
}

static int xa_voice_cb_alive(uint32_t cb) {
    int ok = 0;
    pthread_mutex_lock(&g_xamu);
    for (int i = 0; i < XA_MAX_VOICES; i++)
        if (g_voices[i].used && g_voices[i].callback == cb) { ok = 1; break; }
    pthread_mutex_unlock(&g_xamu);
    return ok;
}

static int xa_eng_cb_alive(uint32_t cb) {
    int ok = 0;
    pthread_mutex_lock(&g_xamu);
    for (int i = 0; i < g_eng_cb_n; i++)
        if (g_eng_cbs[i] == cb) { ok = 1; break; }
    pthread_mutex_unlock(&g_xamu);
    return ok;
}

static void *xa_worker_main(void *arg) {
    (void)arg;
    tm_thread_attach_worker(1u << 20);
    TM_INFO("[xaudio2] worker thread started (%d Hz stereo, quantum %d)", XA_RATE, XA_QUANTUM);

    float mix[XA_QUANTUM * 2];
    uint32_t pass_eng[XA_MAX_ENG_CBS];
    uint32_t pass_vcb[XA_MAX_VOICES];
    uint32_t pass_vreq[XA_MAX_VOICES];
    struct { uint32_t cb, ctx; } done_cbs[64];

    float peak = 0.0f;
    uint64_t stat_frames = 0, stat_cbs = 0;
    struct timespec last_log;
    clock_gettime(CLOCK_MONOTONIC, &last_log);

    for (;;) {
        if (!g_xa_running) { usleep(10000); continue; }
        if (ring_queued() >= XA_TARGET_Q) { usleep(2000); goto maybe_log; }

        int n_eng = 0, n_pv = 0;
        pthread_mutex_lock(&g_xamu);
        for (int i = 0; i < g_eng_cb_n && n_eng < XA_MAX_ENG_CBS; i++)
            if (g_eng_cbs[i] >= 0x10000u) pass_eng[n_eng++] = g_eng_cbs[i];
        for (int i = 0; i < XA_MAX_VOICES; i++) {
            const xa_voice_t *v = &g_voices[i];
            if (!v->used || v->kind != 1 || !v->playing || v->callback < 0x10000u) continue;
            int bps = (v->bits_per_sample / 8) * (v->channels > 0 ? v->channels : 1);
            if (bps <= 0) bps = 4;
            pass_vcb[n_pv] = v->callback;
            pass_vreq[n_pv] = (uint32_t)(XA_QUANTUM * bps);
            n_pv++;
        }
        pthread_mutex_unlock(&g_xamu);

        /* Fire pass-start callbacks so Wwise/Dunia can submit PCM buffers for this quantum. */
        for (int i = 0; i < n_eng; i++)
            if (xa_eng_cb_alive(pass_eng[i])) xa_call_cb1(pass_eng[i], 0);
        for (int i = 0; i < n_pv; i++)
            if (xa_voice_cb_alive(pass_vcb[i])) xa_call_cb2(pass_vcb[i], 0, pass_vreq[i]);

        memset(mix, 0, sizeof mix);
        int ndone = 0;
        int any_data = 0;

        pthread_mutex_lock(&g_xamu);
        for (int vi = 0; vi < XA_MAX_VOICES; vi++) {
            xa_voice_t *v = &g_voices[vi];
            if (!v->used || v->kind != 1 || !v->playing || v->qn == 0) continue;
            int bps = (v->bits_per_sample / 8) * (v->channels > 0 ? v->channels : 1);
            if (bps <= 0) continue;
            double step = ((double)(v->sample_rate > 0 ? v->sample_rate : XA_RATE) * (double)v->freq_ratio) / (double)XA_RATE;
            if (step < 0.01) step = 0.01;
            if (step > 16.0) step = 16.0;
            float gl = v->volume * v->gain_l, gr = v->volume * v->gain_r;
            any_data = 1;

            int f = 0, guard = 0;
            while (f < XA_QUANTUM && v->qn > 0 && guard++ < XA_QUANTUM + XA_MAX_BUFS * 2) {
                xa_buf_t *b = &v->q[v->qh];
                uint32_t total = b->bytes / (uint32_t)bps;
                uint32_t end = (b->play_len && b->play_begin + b->play_len <= total)
                               ? (b->play_begin + b->play_len) : total;
                uint32_t fi = (uint32_t)v->cur_pos;
                if (fi >= end || b->data_va < 0x10000u || b->data_va >= 0xF0000000u) {
                    if (v->loops_left > 0 && b->data_va >= 0x10000u && end > b->loop_begin) {
                        if (v->loops_left < 255) v->loops_left--;
                        v->cur_pos = (double)b->loop_begin;
                        continue;
                    }
                    if (v->callback >= 0x10000u && ndone < 64) {
                        done_cbs[ndone].cb = v->callback;
                        done_cbs[ndone].ctx = b->context;
                        ndone++;
                    }
                    v->qh = (v->qh + 1) % XA_MAX_BUFS;
                    v->qn--;
                    v->cur_pos = v->qn > 0 ? (double)v->q[v->qh].play_begin : 0.0;
                    v->loops_left = v->qn > 0 ? v->q[v->qh].loop_count : 0;
                    continue;
                }
                const uint8_t *d = G2H(b->data_va);
                float sl = xa_read_sample(v, d, b->bytes, fi, 0);
                float sr = v->channels >= 2 ? xa_read_sample(v, d, b->bytes, fi, 1) : sl;
                mix[f * 2 + 0] += sl * gl;
                mix[f * 2 + 1] += sr * gr;
                v->cur_pos += step;
                v->samples_played++;
                f++;
            }
            /* Retire any buffer finished on the exact last frame immediately. */
            while (v->qn > 0) {
                xa_buf_t *b = &v->q[v->qh];
                uint32_t total = b->bytes / (uint32_t)bps;
                uint32_t end = (b->play_len && b->play_begin + b->play_len <= total)
                               ? (b->play_begin + b->play_len) : total;
                if ((uint32_t)v->cur_pos < end && b->data_va >= 0x10000u) break;
                if (v->loops_left > 0 && b->data_va >= 0x10000u && end > b->loop_begin) {
                    if (v->loops_left < 255) v->loops_left--;
                    v->cur_pos = (double)b->loop_begin;
                    break;
                }
                if (v->callback >= 0x10000u && ndone < 64) {
                    done_cbs[ndone].cb = v->callback;
                    done_cbs[ndone].ctx = b->context;
                    ndone++;
                }
                v->qh = (v->qh + 1) % XA_MAX_BUFS;
                v->qn--;
                v->cur_pos = v->qn > 0 ? (double)v->q[v->qh].play_begin : 0.0;
                v->loops_left = v->qn > 0 ? v->q[v->qh].loop_count : 0;
            }
        }
        pthread_mutex_unlock(&g_xamu);

        for (int i = 0; i < XA_QUANTUM * 2; i++) {
            float ax = fabsf(mix[i]);
            if (ax > peak) peak = ax;
        }
        if (any_data) {
            ring_push(mix, XA_QUANTUM);
            stat_frames += XA_QUANTUM;
        }

        for (int i = 0; i < ndone; i++) {
            if (xa_voice_cb_alive(done_cbs[i].cb))
                xa_call_cb2(done_cbs[i].cb, 4, done_cbs[i].ctx); /* OnBufferEnd */
            stat_cbs++;
        }
        for (int i = 0; i < n_pv; i++)
            if (xa_voice_cb_alive(pass_vcb[i])) xa_call_cb1(pass_vcb[i], 1); /* OnVoiceProcessingPassEnd */
        for (int i = 0; i < n_eng; i++)
            if (xa_eng_cb_alive(pass_eng[i])) xa_call_cb1(pass_eng[i], 1);   /* OnProcessingPassEnd */

        if (!any_data) usleep(5000);

    maybe_log:;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double dt = (double)(now.tv_sec - last_log.tv_sec) + (double)(now.tv_nsec - last_log.tv_nsec) * 1e-9;
        if (dt >= 10.0) {
            TM_INFO("[xaudio2] last %.1fs: peak %.3f frames %llu cbs %llu ring %u",
                    dt, peak, (unsigned long long)stat_frames, (unsigned long long)stat_cbs, ring_queued());
            last_log = now;
            peak = 0.0f;
            stat_frames = stat_cbs = 0;
        }
    }
    return NULL;
}

static void xa_ensure_worker(void) {
    ac_dsound_ensure_started();
    pthread_mutex_lock(&g_xamu);
    if (!g_xa_worker_started) {
        g_xa_worker_started = 1;
        pthread_t th;
        if (pthread_create(&th, NULL, xa_worker_main, NULL) == 0) pthread_detach(th);
    }
    pthread_mutex_unlock(&g_xamu);
}

static xa_voice_t *alloc_voice(int kind) {
    pthread_mutex_lock(&g_xamu);
    for (int i = 0; i < XA_MAX_VOICES; i++) {
        if (!g_voices[i].used) {
            xa_voice_t *v = &g_voices[i];
            memset(v, 0, sizeof *v);
            v->used = 1;
            v->kind = kind;
            v->channels = 2;
            v->sample_rate = XA_RATE;
            v->bits_per_sample = 16;
            v->volume = 1.0f;
            v->freq_ratio = 1.0f;
            v->gain_l = 1.0f;
            v->gain_r = 1.0f;
            pthread_mutex_unlock(&g_xamu);
            return v;
        }
    }
    pthread_mutex_unlock(&g_xamu);
    return NULL;
}

static xa_voice_t *voice_of(uint32_t obj) { return (xa_voice_t *)tm_com_host(obj); }

/* ---- IXAudio2Voice common methods (0..18, __stdcall) ---- */
static void xv_GetVoiceDetails(void) {
    /* XAudio2.7 XAUDIO2_VOICE_DETAILS (12 bytes): CreationFlags +0, InputChannels +4, InputSampleRate +8 */
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t out = ARG(1);
    if (out) {
        wr32(out + 0, 0);
        wr32(out + 4, (uint32_t)(v && v->channels ? v->channels : 2));
        wr32(out + 8, (uint32_t)(v && v->sample_rate ? v->sample_rate : XA_RATE));
    }
    RET(0, 2);
}
static void xv_ok2(void) { RET(0, 2); }
static void xv_ok3(void) { RET(0, 3); }
static void xv_ok4(void) { RET(0, 4); }
static void xv_ok5(void) { RET(0, 5); }
static void xv_GetEffectState(void) { if (ARG(2)) wr32(ARG(2), 0); RET(0, 3); }
static void xv_GetFilterParameters(void) { if (ARG(1)) memset(G2H(ARG(1)), 0, 12); RET(0, 2); }
static void xv_GetOutputFilterParameters(void) { if (ARG(2)) memset(G2H(ARG(2)), 0, 12); RET(0, 3); }
static void xv_SetVolume(void) {
    xa_voice_t *v = voice_of(ARG(0));
    if (v) v->volume = u32_to_f32(ARG(1));
    RET(0, 3);
}
static void xv_GetVolume(void) {
    xa_voice_t *v = voice_of(ARG(0));
    if (ARG(1)) wr32(ARG(1), f32_to_u32(v ? v->volume : 1.0f));
    RET(0, 2);
}
static void xv_SetChannelVolumes(void) {
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t n = ARG(1), p = ARG(2);
    if (v && p && n >= 1) {
        v->gain_l = u32_to_f32(rd32(p));
        v->gain_r = n >= 2 ? u32_to_f32(rd32(p + 4)) : v->gain_l;
    }
    RET(0, 4);
}
static void xv_GetChannelVolumes(void) {
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t n = ARG(1), p = ARG(2);
    if (p) {
        for (uint32_t i = 0; i < n; i++)
            wr32(p + i * 4, f32_to_u32(v ? (i == 0 ? v->gain_l : v->gain_r) : 1.0f));
    }
    RET(0, 3);
}
static void xv_SetOutputMatrix(void) {
    /* (this, pDestVoice, SrcCh, DstCh, pLevelMatrix, OperationSet) */
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t src = ARG(2), dst = ARG(3), mva = ARG(4);
    if (v && mva && src >= 1 && dst >= 1 && src <= 16 && dst <= 16) {
        float l = 0.0f, r = 0.0f;
        for (uint32_t s = 0; s < src; s++) {
            l += u32_to_f32(rd32(mva + (0 * src + s) * 4));
            r += dst >= 2 ? u32_to_f32(rd32(mva + (1 * src + s) * 4)) : u32_to_f32(rd32(mva + (0 * src + s) * 4));
        }
        if (src > 1) { l /= (float)src; r /= (float)src; }
        v->gain_l = l;
        v->gain_r = r;
    }
    RET(0, 6);
}
static void xv_GetOutputMatrix(void) {
    uint32_t src = ARG(2), dst = ARG(3), mva = ARG(4);
    if (mva && src <= 16 && dst <= 16) memset(G2H(mva), 0, (size_t)src * dst * 4u);
    RET(0, 5);
}
static void xv_DestroyVoice(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) { v->playing = 0; v->qn = 0; v->used = 0; }
    pthread_mutex_unlock(&g_xamu);
    RET(0, 1);
}

/* ---- IXAudio2SourceVoice extra methods (19..28, __stdcall) ---- */
static void xsv_Start(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) v->playing = 1;
    pthread_mutex_unlock(&g_xamu);
    RET(0, 3);
}
static void xsv_Stop(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) v->playing = 0;
    pthread_mutex_unlock(&g_xamu);
    RET(0, 3);
}
static void xsv_SubmitSourceBuffer(void) {
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t bp = ARG(1);
    if (!v || !bp) RET(E_INVALIDARG, 3);
    /* XAUDIO2_BUFFER (x86, #pragma pack(1), 36 bytes):
     * 0 Flags, 4 AudioBytes, 8 pAudioData, 12 PlayBegin, 16 PlayLength,
     * 20 LoopBegin, 24 LoopLength, 28 LoopCount, 32 pContext */
    pthread_mutex_lock(&g_xamu);
    if (v->qn < XA_MAX_BUFS) {
        int idx = (v->qh + v->qn) % XA_MAX_BUFS;
        xa_buf_t *b = &v->q[idx];
        b->flags      = rd32(bp + 0);
        b->bytes      = rd32(bp + 4);
        b->data_va    = rd32(bp + 8);
        b->play_begin = rd32(bp + 12);
        b->play_len   = rd32(bp + 16);
        b->loop_begin = rd32(bp + 20);
        b->loop_len   = rd32(bp + 24);
        b->loop_count = rd32(bp + 28);
        b->context    = rd32(bp + 32);
        if (v->qn == 0) { v->cur_pos = (double)b->play_begin; v->loops_left = b->loop_count; }
        v->qn++;
    }
    pthread_mutex_unlock(&g_xamu);
    RET(0, 3);
}
static void xsv_FlushSourceBuffers(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) { v->qn = 0; v->qh = 0; v->cur_pos = 0.0; v->loops_left = 0; }
    pthread_mutex_unlock(&g_xamu);
    RET(0, 1);
}
static void xsv_Discontinuity(void) { RET(0, 1); }
static void xsv_ExitLoop(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) v->loops_left = 0;
    pthread_mutex_unlock(&g_xamu);
    RET(0, 2);
}
static void xsv_GetState(void) {
    /* XAudio2.7 IXAudio2SourceVoice::GetState(this, pVoiceState) -> 2 args!
     * XAUDIO2_VOICE_STATE (x86, #pragma pack(1), 16 bytes):
     * 0 pCurrentBufferContext (4B), 4 BuffersQueued (4B), 8 SamplesPlayed (8B) */
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t out = ARG(1);
    if (out) {
        pthread_mutex_lock(&g_xamu);
        wr32(out + 0, (v && v->qn > 0) ? v->q[v->qh].context : 0);
        wr32(out + 4, (uint32_t)(v ? v->qn : 0));
        uint64_t sp = v ? v->samples_played : 0;
        wr32(out + 8, (uint32_t)(sp & 0xFFFFFFFFu));
        wr32(out + 12, (uint32_t)(sp >> 32));
        pthread_mutex_unlock(&g_xamu);
    }
    RET(0, 2);
}
static void xsv_SetFrequencyRatio(void) {
    xa_voice_t *v = voice_of(ARG(0));
    if (v) v->freq_ratio = u32_to_f32(ARG(1));
    RET(0, 3);
}
static void xsv_GetFrequencyRatio(void) {
    xa_voice_t *v = voice_of(ARG(0));
    if (ARG(1)) wr32(ARG(1), f32_to_u32(v ? v->freq_ratio : 1.0f));
    RET(0, 2);
}
static void xsv_SetSourceSampleRate(void) {
    xa_voice_t *v = voice_of(ARG(0));
    if (v && ARG(1)) v->sample_rate = (int)ARG(1);
    RET(0, 2);
}

/* ---- IXAudio2 (2.7) methods (0..15, __stdcall) ---- */
static void xa2_QI(void) {
    if (ARG(2)) wr32(ARG(2), ARG(0));
    tm_com_addref(ARG(0));
    RET(0, 3);
}
static void xa2_AddRef(void) { RET(tm_com_addref(ARG(0)), 1); }
static void xa2_Release(void) { RET(tm_com_release(ARG(0), NULL), 1); }
static void xa2_GetDeviceCount(void) { if (ARG(1)) wr32(ARG(1), 1); RET(0, 2); }
static void xa2_GetDeviceDetails(void) {
    uint32_t out = ARG(2);
    if (!out) RET(E_INVALIDARG, 3);
    uint8_t *d = G2H(out);
    memset(d, 0, 1068);
    const char *id = "default", *name = "Android Audio";
    for (int i = 0; id[i]; i++) { d[i * 2] = (uint8_t)id[i]; d[i * 2 + 1] = 0; }
    for (int i = 0; name[i]; i++) { d[512 + i * 2] = (uint8_t)name[i]; d[512 + i * 2 + 1] = 0; }
    uint32_t role = 0xFu; memcpy(d + 1024, &role, 4);
    uint16_t fmt = 0xFFFEu, ch = 2, align = 4, bits = 16, cb = 22, vbits = 16;
    uint32_t rate = XA_RATE, avg = XA_RATE * 4u, cmask = 3u;
    memcpy(d + 1028 + 0,  &fmt,   2);
    memcpy(d + 1028 + 2,  &ch,    2);
    memcpy(d + 1028 + 4,  &rate,  4);
    memcpy(d + 1028 + 8,  &avg,   4);
    memcpy(d + 1028 + 12, &align, 2);
    memcpy(d + 1028 + 14, &bits,  2);
    memcpy(d + 1028 + 16, &cb,    2);
    memcpy(d + 1028 + 18, &vbits, 2);
    memcpy(d + 1028 + 20, &cmask, 4);
    static const uint8_t pcm_guid[16] = { 1,0,0,0, 0,0, 0x10,0, 0x80,0, 0,0xAA,0,0x38,0x9B,0x71 };
    memcpy(d + 1028 + 24, pcm_guid, 16);
    RET(0, 3);
}
static void xa2_Initialize(void) {
    g_xa_running = 1;
    xa_ensure_worker();
    TM_INFO("[xaudio2] IXAudio2::Initialize(flags=%#x, proc=%#x)", ARG(1), ARG(2));
    RET(0, 3);
}
static void xa2_RegisterForCallbacks(void) {
    uint32_t cb = ARG(1);
    if (cb >= 0x10000u) {
        pthread_mutex_lock(&g_xamu);
        int found = 0;
        for (int i = 0; i < g_eng_cb_n; i++) if (g_eng_cbs[i] == cb) { found = 1; break; }
        if (!found && g_eng_cb_n < XA_MAX_ENG_CBS) g_eng_cbs[g_eng_cb_n++] = cb;
        pthread_mutex_unlock(&g_xamu);
        TM_INFO("[xaudio2] RegisterForCallbacks(%08X)", cb);
    }
    RET(0, 2);
}
static void xa2_UnregisterForCallbacks(void) {
    uint32_t cb = ARG(1);
    pthread_mutex_lock(&g_xamu);
    for (int i = 0; i < g_eng_cb_n; i++) {
        if (g_eng_cbs[i] == cb) { g_eng_cbs[i] = g_eng_cbs[--g_eng_cb_n]; break; }
    }
    pthread_mutex_unlock(&g_xamu);
    RET(0, 2);
}
static void xa2_CreateSourceVoice(void) {
    /* (this, ppSourceVoice, pSourceFormat, Flags, MaxFreqRatio, pCallback, pSendList, pEffectChain) */
    uint32_t pp = ARG(1), wfx = ARG(2), cb = ARG(5);
    xa_voice_t *v = alloc_voice(1);
    if (!v) RET(0x8007000Eu, 8);
    if (wfx) {
        uint16_t tag = rd16(wfx + 0);
        v->channels        = rd16(wfx + 2);
        v->sample_rate     = (int)rd32(wfx + 4);
        v->bits_per_sample = rd16(wfx + 14);
        v->is_float        = (tag == 3) || (tag == 0xFFFE && rd32(wfx + 24) == 3);
    }
    v->callback = cb;
    uint32_t obj = tm_com_new(&c_xa_source, v);
    if (pp) wr32(pp, obj);
    static int sv_log = 0;
    if (sv_log++ < 8)
        TM_INFO("[xaudio2] CreateSourceVoice -> %08X (%d ch %d Hz %d-bit %s cb=%08X)",
                obj, v->channels, v->sample_rate, v->bits_per_sample, v->is_float ? "float" : "pcm", cb);
    RET(0, 8);
}
static void xa2_CreateSubmixVoice(void) {
    /* (this, ppSubmixVoice, InputChannels, InputSampleRate, Flags, ProcessingStage, pSendList, pEffectChain) */
    xa_voice_t *v = alloc_voice(2);
    if (!v) RET(0x8007000Eu, 8);
    v->channels = ARG(2) ? (int)ARG(2) : 2;
    v->sample_rate = ARG(3) ? (int)ARG(3) : XA_RATE;
    if (ARG(1)) wr32(ARG(1), tm_com_new(&c_xa_submix, v));
    RET(0, 8);
}
static void xa2_CreateMasteringVoice(void) {
    /* (this, ppMasteringVoice, InputChannels, InputSampleRate, Flags, DeviceIndex, pEffectChain) */
    xa_voice_t *v = alloc_voice(3);
    if (!v) RET(0x8007000Eu, 7);
    v->channels = ARG(2) ? (int)ARG(2) : 2;
    v->sample_rate = ARG(3) ? (int)ARG(3) : XA_RATE;
    uint32_t obj = tm_com_new(&c_xa_master, v);
    if (ARG(1)) wr32(ARG(1), obj);
    g_xa_running = 1;
    xa_ensure_worker();
    TM_INFO("[xaudio2] CreateMasteringVoice -> %08X (%d ch %d Hz)", obj, v->channels, v->sample_rate);
    RET(0, 7);
}
static void xa2_StartEngine(void) { g_xa_running = 1; xa_ensure_worker(); RET(0, 1); }
static void xa2_StopEngine(void) { g_xa_running = 0; RET(0, 1); }
static void xa2_CommitChanges(void) { RET(0, 2); }
static void xa2_GetPerformanceData(void) { if (ARG(1)) memset(G2H(ARG(1)), 0, 64); RET(0, 2); }
static void xa2_SetDebugConfiguration(void) { RET(0, 3); }

static tm_shim_fn xa2_m[] = {
    xa2_QI, xa2_AddRef, xa2_Release,
    xa2_GetDeviceCount, xa2_GetDeviceDetails, xa2_Initialize,
    xa2_RegisterForCallbacks, xa2_UnregisterForCallbacks,
    xa2_CreateSourceVoice, xa2_CreateSubmixVoice, xa2_CreateMasteringVoice,
    xa2_StartEngine, xa2_StopEngine, xa2_CommitChanges,
    xa2_GetPerformanceData, xa2_SetDebugConfiguration,
};

static tm_shim_fn xa_voice_m[] = {
    xv_GetVoiceDetails, xv_ok2, xv_ok2, xv_ok3, xv_ok3,
    xv_GetEffectState, xv_ok5, xv_ok4, xv_ok3, xv_GetFilterParameters,
    xv_ok4, xv_GetOutputFilterParameters, xv_SetVolume, xv_GetVolume,
    xv_SetChannelVolumes, xv_GetChannelVolumes, xv_SetOutputMatrix, xv_GetOutputMatrix,
    xv_DestroyVoice,
};

static tm_shim_fn xa_source_m[] = {
    xv_GetVoiceDetails, xv_ok2, xv_ok2, xv_ok3, xv_ok3,
    xv_GetEffectState, xv_ok5, xv_ok4, xv_ok3, xv_GetFilterParameters,
    xv_ok4, xv_GetOutputFilterParameters, xv_SetVolume, xv_GetVolume,
    xv_SetChannelVolumes, xv_GetChannelVolumes, xv_SetOutputMatrix, xv_GetOutputMatrix,
    xv_DestroyVoice,
    xsv_Start, xsv_Stop, xsv_SubmitSourceBuffer, xsv_FlushSourceBuffers,
    xsv_Discontinuity, xsv_ExitLoop, xsv_GetState,
    xsv_SetFrequencyRatio, xsv_GetFrequencyRatio, xsv_SetSourceSampleRate,
};

uint32_t fc3_xaudio2_create_instance(uint32_t out_pp) {
    if (!c_xa2.vtable) {
        c_xa2       = (tm_com_class){ "IXAudio2",               (int)(sizeof xa2_m / sizeof xa2_m[0]),       xa2_m,       NULL, 0x58410000, 0, 0 };
        c_xa_master = (tm_com_class){ "IXAudio2MasteringVoice", (int)(sizeof xa_voice_m / sizeof xa_voice_m[0]), xa_voice_m, NULL, 0x58410001, 0, 0 };
        c_xa_submix = (tm_com_class){ "IXAudio2SubmixVoice",    (int)(sizeof xa_voice_m / sizeof xa_voice_m[0]), xa_voice_m, NULL, 0x58410002, 0, 0 };
        c_xa_source = (tm_com_class){ "IXAudio2SourceVoice",    (int)(sizeof xa_source_m / sizeof xa_source_m[0]), xa_source_m, NULL, 0x58410003, 0, 0 };
        tm_com_class_init(&c_xa2);
        tm_com_class_init(&c_xa_master);
        tm_com_class_init(&c_xa_submix);
        tm_com_class_init(&c_xa_source);
    }
    uint32_t obj = tm_com_new(&c_xa2, NULL);
    if (out_pp) wr32(out_pp, obj);
    TM_INFO("[xaudio2] CoCreateInstance(CLSID_XAudio2) -> %08X", obj);
    return S_OK;
}
