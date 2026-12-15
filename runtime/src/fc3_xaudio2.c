/*
 * fc3_xaudio2.c - Clean-room 32-bit XAudio2.7 COM + stereo software mixer for Far Cry 3.
 *
 * Dunia 2 (Ubisoft DARE) creates CLSID_XAudio2 ({5A508685-A254-4FBA-9B82-9A24B00306AF}) via
 * CoCreateInstance and drives its audio engine from XAudio2 processing-pass, buffer, and loop
 * callbacks, routing SourceVoices -> SubmixVoices -> MasteringVoice (typically 6 ch 48 kHz)
 * with per-destination output matrices. Mixed 48 kHz stereo float frames flow into a
 * lock-protected ring buffer pulled directly by ac_dsound.c's AAudio callback (zero JIT calls
 * on the real-time audio thread).
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include "tmcom.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

extern void ac_dsound_ensure_started(void);
extern void tm_thread_attach_worker(uint32_t stack_size);
extern int  tm_parallel_jit_enabled(void);

#define XA_RATE        48000
#define XA_MAX_VOICES  512
#define XA_MAX_BUFS    64
#define XA_MAX_ENG_CBS 8
#define XA_MAX_SENDS   8
#define XA_MAX_CH      8
#define XA_RING_FRAMES 32768  /* power of two (~682 ms stereo float ring) */
#define XA_RING_MASK   (XA_RING_FRAMES - 1)
#define XA_QUANTUM     256    /* 5.33 ms per DARE/XAudio2 pass */
#define XA_TARGET_Q    1920   /* ~40 ms ahead of AAudio (< half of DARE's 90 ms ring buffer) */
#define XA_END_OF_STREAM 0x0040u

typedef struct {
    uint32_t data_va;
    uint32_t bytes;
    uint32_t flags;
    uint32_t play_begin, play_len;
    uint32_t loop_begin, loop_len, loop_count;
    uint32_t context;
    int started;
} xa_buf_t;

typedef struct {
    uint32_t dest_obj;            /* COM guest VA of destination voice (0 = default master) */
    int has_matrix;
    int src_ch;
    float mat_l[XA_MAX_CH];       /* downmixed left gain per source channel */
    float mat_r[XA_MAX_CH];       /* downmixed right gain per source channel */
} xa_send_t;

typedef struct {
    int used, kind;               /* 1 = source, 2 = submix, 3 = master */
    uint32_t obj_va;
    int playing;
    int channels, sample_rate, bits_per_sample, is_float;
    float volume;
    float freq_ratio;
    float ch_vol[XA_MAX_CH];
    xa_send_t sends[XA_MAX_SENDS];
    int n_sends;
    uint32_t callback;
    double samples_played_f;
    uint64_t samples_played;
    xa_buf_t q[XA_MAX_BUFS];
    int qh, qn;
    double cur_pos;
    uint32_t loops_left;
} xa_voice_t;

static pthread_mutex_t g_xamu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_ring_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_ring_cv = PTHREAD_COND_INITIALIZER;
static int g_worker_sleeping = 0;
static xa_voice_t g_voices[XA_MAX_VOICES];
static uint32_t g_master_obj;
static uint32_t g_eng_cbs[XA_MAX_ENG_CBS];
static int g_eng_cb_n;
static volatile int g_xa_running;
static int g_xa_worker_started;
static uint32_t g_xa_destroyed_cnt;
static uint64_t g_xa_submit_total, g_xa_start_total, g_xa_callback_total;

typedef struct { uint32_t cb, ctx; int slot; } xa_ev_cb_t;
#define XA_MAX_FLUSH_CBS 1024
static xa_ev_cb_t g_flush_cbs[XA_MAX_FLUSH_CBS];
static int g_flush_cb_n;

static float g_ring[XA_RING_FRAMES * 2];
static uint32_t g_ring_r, g_ring_w;
static uint32_t g_ring_qmin = XA_RING_FRAMES, g_ring_qmax = 0, g_ring_underruns = 0;

static tm_com_class c_xa2, c_xa_master, c_xa_submix, c_xa_source;

static float u32_to_f32(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t f32_to_u32(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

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
    uint32_t q = g_ring_w - g_ring_r;
    if (q > g_ring_qmax) g_ring_qmax = q;
    pthread_mutex_unlock(&g_ring_mu);
}

/* Called on AAudio real-time thread from ac_dsound.c::mix() — never touches JIT or guest code. */
void fc3_xaudio2_mix(float *out, uint32_t frames) {
    pthread_mutex_lock(&g_ring_mu);
    uint32_t avail = g_ring_w - g_ring_r;
    if (avail < g_ring_qmin) g_ring_qmin = avail;
    if (avail < frames && g_ring_w > 0) g_ring_underruns++;
    uint32_t take = frames < avail ? frames : avail;
    for (uint32_t i = 0; i < take; i++) {
        uint32_t idx = (g_ring_r + i) & XA_RING_MASK;
        out[i * 2 + 0] += g_ring[idx * 2 + 0];
        out[i * 2 + 1] += g_ring[idx * 2 + 1];
    }
    g_ring_r += take;
    if (g_worker_sleeping && (g_ring_w - g_ring_r) < XA_TARGET_Q) {
        g_worker_sleeping = 0;
        pthread_cond_signal(&g_ring_cv);
    }
    pthread_mutex_unlock(&g_ring_mu);
}

static xa_voice_t *find_voice_by_obj_locked(uint32_t obj_va) {
    if (!obj_va) obj_va = g_master_obj;
    if (!obj_va) return NULL;
    for (int i = 0; i < XA_MAX_VOICES; i++)
        if (g_voices[i].used && g_voices[i].obj_va == obj_va) return &g_voices[i];
    return NULL;
}

static void init_default_matrix(xa_send_t *sd, int src_ch) {
    if (src_ch < 1) src_ch = 1;
    if (src_ch > XA_MAX_CH) src_ch = XA_MAX_CH;
    sd->src_ch = src_ch;
    for (int s = 0; s < XA_MAX_CH; s++) { sd->mat_l[s] = 0.0f; sd->mat_r[s] = 0.0f; }
    if (src_ch == 1) {
        sd->mat_l[0] = 1.0f; sd->mat_r[0] = 1.0f;
    } else {
        sd->mat_l[0] = 1.0f; sd->mat_r[1] = 1.0f;
        if (src_ch >= 3) { sd->mat_l[2] = 0.7071f; sd->mat_r[2] = 0.7071f; } /* Center */
        if (src_ch >= 4) { sd->mat_l[3] = 0.5f;    sd->mat_r[3] = 0.5f; }    /* LFE */
        if (src_ch >= 5) { sd->mat_l[4] = 0.7071f; }                          /* SL/BL */
        if (src_ch >= 6) { sd->mat_r[5] = 0.7071f; }                          /* SR/BR */
        if (src_ch >= 7) { sd->mat_l[6] = 0.7071f; }
        if (src_ch >= 8) { sd->mat_r[7] = 0.7071f; }
    }
}

/* Compute effective stereo (L, R) weights per source channel across this voice's send graph. */
static float submix_bus_gain_locked(uint32_t obj_va, int depth) {
    if (depth > 8) return 1.0f;
    xa_voice_t *dv = find_voice_by_obj_locked(obj_va);
    if (!dv) return 1.0f;
    float vol = dv->volume;
    if (dv->kind == 3) return vol; /* master */
    if (dv->n_sends <= 0) return vol * submix_bus_gain_locked(g_master_obj, depth + 1);
    float acc = 0.0f;
    for (int i = 0; i < dv->n_sends; i++) {
        xa_send_t *sd = &dv->sends[i];
        float m = 0.0f;
        int nc = sd->src_ch > 0 ? sd->src_ch : 2;
        if (nc > XA_MAX_CH) nc = XA_MAX_CH;
        for (int s = 0; s < nc; s++) {
            /* Use max(|L|, |R|) clamped to 1.0: an identity stereo/5.1 submix pass-through
             * has FL=(1,0), FR=(0,1) -> gain 1.0 (averaging |L|+|R| halved every hop: 0.5^5 = -30 dB!). */
            float g = fmaxf(fabsf(sd->mat_l[s]), fabsf(sd->mat_r[s]));
            if (g > 1.0f) g = 1.0f;
            if (g > m) m = g;
        }
        if (!sd->has_matrix) m = 1.0f;
        acc += m * submix_bus_gain_locked(sd->dest_obj, depth + 1);
    }
    if (acc > 2.0f) acc = 2.0f;
    return vol * acc;
}

static void voice_effective_gains_locked(const xa_voice_t *v, float out_l[XA_MAX_CH], float out_r[XA_MAX_CH]) {
    int nc = v->channels > 0 ? v->channels : 1;
    if (nc > XA_MAX_CH) nc = XA_MAX_CH;
    for (int s = 0; s < XA_MAX_CH; s++) { out_l[s] = 0.0f; out_r[s] = 0.0f; }

    if (v->n_sends <= 0) {
        xa_send_t def;
        init_default_matrix(&def, nc);
        float dg = submix_bus_gain_locked(g_master_obj, 0);
        for (int s = 0; s < nc; s++) {
            float cv = v->volume * v->ch_vol[s] * dg;
            out_l[s] = def.mat_l[s] * cv;
            out_r[s] = def.mat_r[s] * cv;
        }
        return;
    }

    for (int i = 0; i < v->n_sends; i++) {
        const xa_send_t *sd = &v->sends[i];
        float dg = submix_bus_gain_locked(sd->dest_obj, 0);
        for (int s = 0; s < nc; s++) {
            float cv = v->volume * v->ch_vol[s] * dg;
            out_l[s] += sd->mat_l[s] * cv;
            out_r[s] += sd->mat_r[s] * cv;
        }
    }
}

static void apply_send_list_locked(xa_voice_t *v, uint32_t pSendList) {
    v->n_sends = 0;
    if (!pSendList) {
        /* NULL send list in XAudio2 = default single send to mastering voice. */
        v->sends[0].dest_obj = g_master_obj;
        v->sends[0].has_matrix = 0;
        init_default_matrix(&v->sends[0], v->channels);
        v->n_sends = 1;
        return;
    }
    /* XAUDIO2_VOICE_SENDS (x86, #pragma pack(1), 8 bytes): UINT32 SendCount +0, pSends +4.
     * XAUDIO2_SEND_DESCRIPTOR (x86, 8 bytes): UINT32 Flags +0, IXAudio2Voice *pOutputVoice +4. */
    uint32_t cnt = rd32(pSendList + 0);
    uint32_t arr = rd32(pSendList + 4);
    if (cnt > XA_MAX_SENDS) cnt = XA_MAX_SENDS;
    if (cnt == 0 || !arr) return;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t dest = rd32(arr + i * 8u + 4u);
        v->sends[v->n_sends].dest_obj = dest;
        v->sends[v->n_sends].has_matrix = 0;
        init_default_matrix(&v->sends[v->n_sends], v->channels);
        v->n_sends++;
    }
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
    setpriority(PRIO_PROCESS, 0, -14);
    tm_thread_attach_worker(1u << 20);
    TM_INFO("[xaudio2] worker thread started (%d Hz stereo, quantum %d, target_q %d)", XA_RATE, XA_QUANTUM, XA_TARGET_Q);

    float mix[XA_QUANTUM * 2];
    uint32_t pass_eng[XA_MAX_ENG_CBS];
    uint32_t pass_vcb[XA_MAX_VOICES];
    uint32_t pass_vreq[XA_MAX_VOICES];
    xa_ev_cb_t start_cbs[XA_MAX_VOICES];
    xa_ev_cb_t ev_cbs[1024];

    float peak = 0.0f, raw_peak = 0.0f;
    uint64_t stat_frames = 0, stat_cbs = 0;
    struct timespec last_log, last_trace;
    clock_gettime(CLOCK_MONOTONIC, &last_log);
    last_trace = last_log;

    for (;;) {
        if (!g_xa_running) { usleep(10000); continue; }
        /* Wait until AAudio drains the ring below XA_TARGET_Q (40 ms, < half of DARE's 90 ms
         * circular streaming buffer). Because AAudio pulls at an exact hardware-paced 48.0 kHz,
         * this naturally paces XAudio2 passes at exact real time with zero drift or underruns. */
        pthread_mutex_lock(&g_ring_mu);
        if ((g_ring_w - g_ring_r) >= XA_TARGET_Q) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 5000000L;
            if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
            g_worker_sleeping = 1;
            pthread_cond_timedwait(&g_ring_cv, &g_ring_mu, &ts);
            g_worker_sleeping = 0;
            uint32_t q_after = g_ring_w - g_ring_r;
            pthread_mutex_unlock(&g_ring_mu);
            if (q_after >= XA_TARGET_Q) goto maybe_log;
        } else {
            pthread_mutex_unlock(&g_ring_mu);
        }

        int n_eng = 0, n_pv = 0, n_start = 0;
        pthread_mutex_lock(&g_xamu);
        for (int i = 0; i < g_eng_cb_n && n_eng < XA_MAX_ENG_CBS; i++)
            if (g_eng_cbs[i] >= 0x10000u) pass_eng[n_eng++] = g_eng_cbs[i];
        for (int i = 0; i < XA_MAX_VOICES; i++) {
            xa_voice_t *v = &g_voices[i];
            if (!v->used || v->kind != 1 || !v->playing) continue;
            if (v->callback >= 0x10000u) {
                int bps = (v->bits_per_sample / 8) * (v->channels > 0 ? v->channels : 1);
                if (bps <= 0) bps = 4;
                uint32_t req_frames = (uint32_t)(((uint64_t)XA_QUANTUM * (uint64_t)(v->sample_rate > 0 ? v->sample_rate : XA_RATE) + XA_RATE - 1) / XA_RATE);
                pass_vcb[n_pv] = v->callback;
                pass_vreq[n_pv] = req_frames * (uint32_t)bps;
                n_pv++;
            }
        }
        pthread_mutex_unlock(&g_xamu);

        /* Fire pass-start callbacks so DARE/Wwise can submit PCM buffers for this quantum. */
        for (int i = 0; i < n_eng; i++)
            if (xa_eng_cb_alive(pass_eng[i])) { pthread_mutex_lock(&g_xamu); g_xa_callback_total++; pthread_mutex_unlock(&g_xamu); xa_call_cb1(pass_eng[i], 0); }
        for (int i = 0; i < n_pv; i++)
            if (xa_voice_cb_alive(pass_vcb[i])) { pthread_mutex_lock(&g_xamu); g_xa_callback_total++; pthread_mutex_unlock(&g_xamu); xa_call_cb2(pass_vcb[i], 0, pass_vreq[i]); }

        /* Fire OnBufferStart BEFORE mixing frame 0 so DARE captures start_samples == exact
         * buffer start (0) rather than 170 samples late after quantum 0. */
        pthread_mutex_lock(&g_xamu);
        for (int vi = 0; vi < XA_MAX_VOICES; vi++) {
            xa_voice_t *v = &g_voices[vi];
            if (!v->used || v->kind != 1 || !v->playing || v->qn == 0) continue;
            xa_buf_t *b = &v->q[v->qh];
            if (!b->started && b->data_va >= 0x10000u && b->data_va < 0xF0000000u && b->bytes > 0) {
                b->started = 1;
                if (v->callback >= 0x10000u && n_start < XA_MAX_VOICES) {
                    start_cbs[n_start++] = (xa_ev_cb_t){ v->callback, b->context, 3 }; /* OnBufferStart */
                }
            }
        }
        pthread_mutex_unlock(&g_xamu);
        for (int i = 0; i < n_start; i++) {
            if (xa_voice_cb_alive(start_cbs[i].cb)) xa_call_cb2(start_cbs[i].cb, 3, start_cbs[i].ctx);
            stat_cbs++;
        }

        memset(mix, 0, sizeof mix);
        int nev = 0;
        int any_data = 0;

        pthread_mutex_lock(&g_xamu);
        /* Drain pending FlushSourceBuffers OnBufferEnd callbacks so DARE recycles/destroys voices. */
        for (int i = 0; i < g_flush_cb_n && nev < 1024; i++)
            ev_cbs[nev++] = g_flush_cbs[i];
        g_flush_cb_n = 0;
        for (int vi = 0; vi < XA_MAX_VOICES; vi++) {
            xa_voice_t *v = &g_voices[vi];
            if (!v->used || v->kind != 1 || !v->playing || v->qn == 0) continue;
            int bps = (v->bits_per_sample / 8) * (v->channels > 0 ? v->channels : 1);
            if (bps <= 0) continue;
            int nc = v->channels > 0 ? v->channels : 1;
            if (nc > XA_MAX_CH) nc = XA_MAX_CH;
            double step = ((double)(v->sample_rate > 0 ? v->sample_rate : XA_RATE) * (double)v->freq_ratio) / (double)XA_RATE;
            if (step < 0.01) step = 0.01;
            if (step > 16.0) step = 16.0;

            float eff_l[XA_MAX_CH], eff_r[XA_MAX_CH];
            voice_effective_gains_locked(v, eff_l, eff_r);
            any_data = 1;

            int f = 0, guard = 0;
            while (f < XA_QUANTUM && v->qn > 0 && guard++ < XA_QUANTUM + XA_MAX_BUFS * 4) {
                xa_buf_t *b = &v->q[v->qh];
                uint32_t total = b->bytes / (uint32_t)bps;
                uint32_t end = (b->play_len && b->play_begin + b->play_len <= total)
                               ? (b->play_begin + b->play_len) : total;
                uint32_t loop_end = (v->loops_left > 0 && b->loop_len && b->loop_begin + b->loop_len <= total)
                                    ? (b->loop_begin + b->loop_len) : end;
                if (!b->started && b->data_va >= 0x10000u && b->data_va < 0xF0000000u && end > 0) {
                    b->started = 1;
                    if (v->callback >= 0x10000u && nev < 512) {
                        ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, b->context, 3 }; /* OnBufferStart (chained buf) */
                    }
                }
                uint32_t fi = (uint32_t)v->cur_pos;
                if (v->loops_left > 0 && b->data_va >= 0x10000u && b->data_va < 0xF0000000u && loop_end > b->loop_begin && fi >= loop_end) {
                    if (v->loops_left < 255) v->loops_left--;
                    v->cur_pos = (double)b->loop_begin + (v->cur_pos - (double)loop_end);
                    if (v->cur_pos < (double)b->loop_begin || v->cur_pos >= (double)loop_end) v->cur_pos = (double)b->loop_begin;
                    if (v->callback >= 0x10000u && nev < 512) {
                        ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, b->context, 5 }; /* OnLoopEnd */
                    }
                    continue;
                }
                if (fi >= end || b->data_va < 0x10000u || b->data_va >= 0xF0000000u) {
                    uint32_t bflags = b->flags;
                    if (v->callback >= 0x10000u && nev < 512) {
                        ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, b->context, 4 }; /* OnBufferEnd */
                    }
                    if ((bflags & XA_END_OF_STREAM) && v->callback >= 0x10000u && nev < 512) {
                        ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, 0, 2 }; /* OnStreamEnd */
                    }
                    v->qh = (v->qh + 1) % XA_MAX_BUFS;
                    v->qn--;
                    v->cur_pos = v->qn > 0 ? (double)v->q[v->qh].play_begin : 0.0;
                    v->loops_left = v->qn > 0 ? v->q[v->qh].loop_count : 0;
                    continue;
                }
                const uint8_t *d = G2H(b->data_va);
                uint32_t fi1 = fi + 1u;
                if (fi1 >= end) {
                    fi1 = (v->loops_left > 0 && b->loop_begin < end) ? b->loop_begin : fi;
                } else if (v->loops_left > 0 && loop_end > b->loop_begin && fi1 >= loop_end) {
                    fi1 = b->loop_begin;
                }
                float frac = (float)(v->cur_pos - (double)fi);
                float ml = 0.0f, mr = 0.0f;
                for (int s = 0; s < nc; s++) {
                    float s0 = xa_read_sample(v, d, b->bytes, fi, s);
                    float s1 = (fi1 == fi) ? s0 : xa_read_sample(v, d, b->bytes, fi1, s);
                    float smp = s0 + (s1 - s0) * frac;
                    float as = fabsf(smp);
                    if (as > raw_peak) raw_peak = as;
                    ml += smp * eff_l[s];
                    mr += smp * eff_r[s];
                }
                mix[f * 2 + 0] += ml;
                mix[f * 2 + 1] += mr;
                v->cur_pos += step;
                v->samples_played_f += step;
                v->samples_played = (uint64_t)v->samples_played_f;
                f++;
            }
            /* Retire any buffer finished on the exact last frame immediately. */
            while (v->qn > 0) {
                xa_buf_t *b = &v->q[v->qh];
                uint32_t total = b->bytes / (uint32_t)bps;
                uint32_t end = (b->play_len && b->play_begin + b->play_len <= total)
                               ? (b->play_begin + b->play_len) : total;
                uint32_t loop_end = (v->loops_left > 0 && b->loop_len && b->loop_begin + b->loop_len <= total)
                                    ? (b->loop_begin + b->loop_len) : end;
                if (v->loops_left > 0 && b->data_va >= 0x10000u && b->data_va < 0xF0000000u && loop_end > b->loop_begin && (uint32_t)v->cur_pos >= loop_end) {
                    if (v->loops_left < 255) v->loops_left--;
                    v->cur_pos = (double)b->loop_begin + (v->cur_pos - (double)loop_end);
                    if (v->cur_pos < (double)b->loop_begin || v->cur_pos >= (double)loop_end) v->cur_pos = (double)b->loop_begin;
                    if (v->callback >= 0x10000u && nev < 512) {
                        ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, b->context, 5 }; /* OnLoopEnd */
                    }
                    break;
                }
                if ((uint32_t)v->cur_pos < end && b->data_va >= 0x10000u && b->data_va < 0xF0000000u) break;
                uint32_t bflags = b->flags;
                if (v->callback >= 0x10000u && nev < 512) {
                    ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, b->context, 4 }; /* OnBufferEnd */
                }
                if ((bflags & XA_END_OF_STREAM) && v->callback >= 0x10000u && nev < 512) {
                    ev_cbs[nev++] = (xa_ev_cb_t){ v->callback, 0, 2 }; /* OnStreamEnd */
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

        for (int i = 0; i < nev; i++) {
            if (xa_voice_cb_alive(ev_cbs[i].cb)) {
                if (ev_cbs[i].slot == 2) xa_call_cb1(ev_cbs[i].cb, 2);
                else xa_call_cb2(ev_cbs[i].cb, ev_cbs[i].slot, ev_cbs[i].ctx);
            }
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
        double trace_dt = (double)(now.tv_sec - last_trace.tv_sec) + (double)(now.tv_nsec - last_trace.tv_nsec) * 1e-9;
        if (trace_dt >= 3.0) {
            pthread_mutex_lock(&g_xamu);
            int used_v = 0, source_v = 0, playing_v = 0, queued_v = 0;
            for (int vi = 0; vi < XA_MAX_VOICES; vi++) {
                xa_voice_t *v = &g_voices[vi];
                if (!v->used) continue;
                used_v++;
                if (v->kind == 1) { source_v++; if (v->playing) playing_v++; queued_v += v->qn; }
            }
            uint32_t eng_v = (uint32_t)g_eng_cb_n;
            uint32_t master_v = g_master_obj;
            uint64_t submits_v = g_xa_submit_total, starts_v = g_xa_start_total, callbacks_v = g_xa_callback_total;
            pthread_mutex_unlock(&g_xamu);
            TM_INFO("[xaudio2] init-trace running=%d worker=1 voices=%d source=%d playing=%d queued=%d engine-cb=%u master=%08X submit=%llu start=%llu callbacks=%llu",
                    (int)g_xa_running, used_v, source_v, playing_v, queued_v, eng_v, master_v,
                    (unsigned long long)submits_v, (unsigned long long)starts_v, (unsigned long long)callbacks_v);
            last_trace = now;
        }
        if (dt >= 10.0) {
            pthread_mutex_lock(&g_ring_mu);
            uint32_t qnow = g_ring_w - g_ring_r, qmin = g_ring_qmin, qmax = g_ring_qmax, ur = g_ring_underruns;
            g_ring_qmin = qnow; g_ring_qmax = qnow; g_ring_underruns = 0;
            pthread_mutex_unlock(&g_ring_mu);
            double khz = dt > 0.0 ? ((double)stat_frames / dt) * 1e-3 : 0.0;
            pthread_mutex_lock(&g_xamu);
            int used_v = 0;
            for (int vi = 0; vi < XA_MAX_VOICES; vi++) if (g_voices[vi].used) used_v++;
            uint32_t dest_v = g_xa_destroyed_cnt;
            pthread_mutex_unlock(&g_xamu);
            TM_INFO("[xaudio2] last %.1fs: peak %.3f (raw %.3f) voices=%d/%d (dest=%u) frames %llu (%.1fkHz) cbs %llu q %u..%u now=%u ur=%u",
                    dt, peak, raw_peak, used_v, XA_MAX_VOICES, dest_v,
                    (unsigned long long)stat_frames, khz,
                    (unsigned long long)stat_cbs, qmin, qmax, qnow, ur);
            last_log = now;
            peak = 0.0f;
            raw_peak = 0.0f;
            stat_frames = stat_cbs = 0;
        }
    }
    return NULL;
}

static void xa_ensure_worker(void) {
    ac_dsound_ensure_started();
    pthread_mutex_lock(&g_xamu);
    if (!g_xa_worker_started) {
        pthread_t th;
        int rc = pthread_create(&th, NULL, xa_worker_main, NULL);
        if (rc == 0) { g_xa_worker_started = 1; pthread_detach(th); }
        else TM_ERR("[xaudio2] worker pthread_create failed: %d", rc);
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
            for (int c = 0; c < XA_MAX_CH; c++) v->ch_vol[c] = 1.0f;
            pthread_mutex_unlock(&g_xamu);
            return v;
        }
    }
    pthread_mutex_unlock(&g_xamu);
    TM_WARN("[xaudio2] alloc_voice FULL (max=%d, kind=%d)", XA_MAX_VOICES, kind);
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
static void xv_SetOutputVoices(void) {
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t pSendList = ARG(1);
    if (v) {
        pthread_mutex_lock(&g_xamu);
        apply_send_list_locked(v, pSendList);
        pthread_mutex_unlock(&g_xamu);
        static int sl_log = 0;
        if (sl_log++ < 12)
            TM_INFO("[xaudio2] SetOutputVoices(v=%08X kind=%d n_sends=%d d0=%08X)",
                    ARG(0), v->kind, v->n_sends, v->n_sends > 0 ? v->sends[0].dest_obj : 0);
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
    float vol = u32_to_f32(ARG(1));
    if (v) {
        pthread_mutex_lock(&g_xamu);
        v->volume = vol;
        pthread_mutex_unlock(&g_xamu);
    }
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
        pthread_mutex_lock(&g_xamu);
        for (uint32_t i = 0; i < n && i < XA_MAX_CH; i++)
            v->ch_vol[i] = u32_to_f32(rd32(p + i * 4u));
        pthread_mutex_unlock(&g_xamu);
    }
    RET(0, 4);
}
static void xv_GetChannelVolumes(void) {
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t n = ARG(1), p = ARG(2);
    if (p) {
        for (uint32_t i = 0; i < n; i++)
            wr32(p + i * 4, f32_to_u32(v && i < XA_MAX_CH ? v->ch_vol[i] : 1.0f));
    }
    RET(0, 3);
}
static void xv_SetOutputMatrix(void) {
    /* (this, pDestVoice, SrcCh, DstCh, pLevelMatrix, OperationSet)
     * Matrix layout (row-major): pLevelMatrix[dst_ch * SrcCh + src_ch].
     * Downmix multi-channel destinations (5.1/7.1) to stereo per-destination send without
     * clobbering other sends on the same voice (e.g. main dry bus vs low-level reverb aux). */
    xa_voice_t *v = voice_of(ARG(0));
    uint32_t dest = ARG(1), src = ARG(2), dst = ARG(3), mva = ARG(4);
    if (v && mva && src >= 1 && dst >= 1 && src <= 16 && dst <= 16) {
        if (dest == 0) {
            if (v->n_sends == 1) dest = v->sends[0].dest_obj;
            else dest = g_master_obj;
        }
        pthread_mutex_lock(&g_xamu);
        xa_send_t *sd = NULL;
        for (int i = 0; i < v->n_sends; i++) {
            if (v->sends[i].dest_obj == dest || (v->sends[i].dest_obj == 0 && dest == g_master_obj)) {
                sd = &v->sends[i];
                break;
            }
        }
        if (!sd && v->n_sends < XA_MAX_SENDS) {
            sd = &v->sends[v->n_sends++];
            memset(sd, 0, sizeof *sd);
            sd->dest_obj = dest;
        }
        if (sd) {
            sd->has_matrix = 1;
            sd->src_ch = (int)(src > XA_MAX_CH ? XA_MAX_CH : src);
            for (int s = 0; s < XA_MAX_CH; s++) { sd->mat_l[s] = 0.0f; sd->mat_r[s] = 0.0f; }
            for (uint32_t s = 0; s < src && s < XA_MAX_CH; s++) {
                float fl = 0.0f, fr = 0.0f;
                for (uint32_t d = 0; d < dst; d++) {
                    float w = u32_to_f32(rd32(mva + (d * src + s) * 4u));
                    if (w == 0.0f) continue;
                    if (dst == 1) {
                        fl += w; fr += w;
                    } else if (d == 0) {
                        fl += w;                       /* FL */
                    } else if (d == 1) {
                        fr += w;                       /* FR */
                    } else if (d == 2) {
                        fl += w * 0.7071f; fr += w * 0.7071f; /* FC (dialogue/center) */
                    } else if (d == 3) {
                        fl += w * 0.5f;    fr += w * 0.5f;    /* LFE */
                    } else if ((d & 1u) == 0) {
                        fl += w * 0.7071f;             /* SL / BL */
                    } else {
                        fr += w * 0.7071f;             /* SR / BR */
                    }
                }
                sd->mat_l[s] = fl;
                sd->mat_r[s] = fr;
            }
            static int mx_log = 0;
            if (mx_log++ < 16)
                TM_INFO("[xaudio2] SetOutputMatrix(v=%08X->%08X %ux%u) s0=(%.3f,%.3f) s1=(%.3f,%.3f)",
                        ARG(0), dest, src, dst, sd->mat_l[0], sd->mat_r[0], sd->mat_l[1], sd->mat_r[1]);
        }
        pthread_mutex_unlock(&g_xamu);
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
    if (v) { v->playing = 0; v->qn = 0; v->used = 0; v->obj_va = 0; g_xa_destroyed_cnt++; }
    pthread_mutex_unlock(&g_xamu);
    RET(0, 1);
}

/* ---- IXAudio2SourceVoice extra methods (19..28, __stdcall) ---- */
static void xsv_Start(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) { v->playing = 1; g_xa_start_total++; }
    uint32_t qn = v ? (uint32_t)v->qn : 0;
    pthread_mutex_unlock(&g_xamu);
    static int start_log = 0;
    if (start_log++ < 32) TM_INFO("[xaudio2] SourceVoice::Start voice=%08X valid=%d queued=%u", ARG(0), v != NULL, qn);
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
        b->started    = 0;
        if (v->qn == 0) { v->cur_pos = (double)b->play_begin; v->loops_left = b->loop_count; }
        v->qn++;
        g_xa_submit_total++;
        static int sb_log = 0;
        if (sb_log++ < 32)
            TM_INFO("[xaudio2] SubmitSourceBuffer(v=%08X bytes=%u flags=%#x play=%u+%u loop=%u+%u x%u ctx=%08X)",
                    ARG(0), b->bytes, b->flags, b->play_begin, b->play_len,
                    b->loop_begin, b->loop_len, b->loop_count, b->context);
    }
    pthread_mutex_unlock(&g_xamu);
    RET(0, 3);
}
static void xsv_FlushSourceBuffers(void) {
    xa_voice_t *v = voice_of(ARG(0));
    pthread_mutex_lock(&g_xamu);
    if (v) {
        /* Per XAudio2.7 spec, FlushSourceBuffers queues OnBufferEnd for every removed buffer
         * so DARE/Wwise releases buffer contexts and recycles/destroys finished voices. */
        if (v->callback >= 0x10000u) {
            for (int i = 0; i < v->qn; i++) {
                xa_buf_t *b = &v->q[(v->qh + i) % XA_MAX_BUFS];
                if (g_flush_cb_n < XA_MAX_FLUSH_CBS) {
                    g_flush_cbs[g_flush_cb_n++] = (xa_ev_cb_t){ v->callback, b->context, 4 };
                }
            }
        }
        v->qn = 0; v->qh = 0; v->cur_pos = 0.0; v->loops_left = 0;
    }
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
    uint32_t pp = ARG(1), wfx = ARG(2), cb = ARG(5), send_list = ARG(6);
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
    pthread_mutex_lock(&g_xamu);
    v->obj_va = obj;
    apply_send_list_locked(v, send_list);
    pthread_mutex_unlock(&g_xamu);
    if (pp) wr32(pp, obj);
    static int sv_log = 0;
    uint16_t fmt_tag = wfx ? rd16(wfx + 0) : 1;
    if (sv_log++ < 12 || (fmt_tag != 1 && fmt_tag != 3 && fmt_tag != 0xFFFE))
        TM_INFO("[xaudio2] CreateSourceVoice -> %08X (tag=%#x %d ch %d Hz %d-bit %s cb=%08X sends=%d d0=%08X)",
                obj, fmt_tag, v->channels, v->sample_rate, v->bits_per_sample, v->is_float ? "float" : "pcm",
                cb, v->n_sends, v->n_sends > 0 ? v->sends[0].dest_obj : 0);
    RET(0, 8);
}
static void xa2_CreateSubmixVoice(void) {
    /* (this, ppSubmixVoice, InputChannels, InputSampleRate, Flags, ProcessingStage, pSendList, pEffectChain) */
    xa_voice_t *v = alloc_voice(2);
    if (!v) RET(0x8007000Eu, 8);
    v->channels = ARG(2) ? (int)ARG(2) : 2;
    v->sample_rate = ARG(3) ? (int)ARG(3) : XA_RATE;
    uint32_t obj = tm_com_new(&c_xa_submix, v);
    pthread_mutex_lock(&g_xamu);
    v->obj_va = obj;
    apply_send_list_locked(v, ARG(6));
    pthread_mutex_unlock(&g_xamu);
    if (ARG(1)) wr32(ARG(1), obj);
    static int sm_log = 0;
    if (sm_log++ < 8)
        TM_INFO("[xaudio2] CreateSubmixVoice -> %08X (%d ch %d Hz stage=%u sends=%d)",
                obj, v->channels, v->sample_rate, ARG(5), v->n_sends);
    RET(0, 8);
}
static void xa2_CreateMasteringVoice(void) {
    /* (this, ppMasteringVoice, InputChannels, InputSampleRate, Flags, DeviceIndex, pEffectChain) */
    xa_voice_t *v = alloc_voice(3);
    if (!v) RET(0x8007000Eu, 7);
    v->channels = ARG(2) ? (int)ARG(2) : 2;
    v->sample_rate = ARG(3) ? (int)ARG(3) : XA_RATE;
    uint32_t obj = tm_com_new(&c_xa_master, v);
    pthread_mutex_lock(&g_xamu);
    v->obj_va = obj;
    g_master_obj = obj;
    pthread_mutex_unlock(&g_xamu);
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
    xv_GetVoiceDetails, xv_SetOutputVoices, xv_ok2, xv_ok3, xv_ok3,
    xv_GetEffectState, xv_ok5, xv_ok4, xv_ok3, xv_GetFilterParameters,
    xv_ok4, xv_GetOutputFilterParameters, xv_SetVolume, xv_GetVolume,
    xv_SetChannelVolumes, xv_GetChannelVolumes, xv_SetOutputMatrix, xv_GetOutputMatrix,
    xv_DestroyVoice,
};

static tm_shim_fn xa_source_m[] = {
    xv_GetVoiceDetails, xv_SetOutputVoices, xv_ok2, xv_ok3, xv_ok3,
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
