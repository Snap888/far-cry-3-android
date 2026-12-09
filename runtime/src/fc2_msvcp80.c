/*
 * fc2_msvcp80.c - Clean-room MSVCP80.dll (MSVC 8.0 C++ STL) shim implementation for Far Cry 2.
 * Covers all 75 MSVCP80.dll imports used by Dunia.dll (basic_string<char/uint16>,
 * char_traits<char/uint16>, basic_ostringstream, basic_istringstream, basic_stringstream<uint16>,
 * basic_streambuf, basic_ios, ios_base, endl, numeric_limits<float>::epsilon, uncaught_exception).
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <float.h>
#include <pthread.h>

/* ---------------------------------------------------------------- MSVC 8.0 std::basic_string (28 bytes)
 * Layout verified against Dunia.dll disassembly:
 *   +0  : uint32_t _Alval (allocator / proxy padding)
 *   +4  : union { char _Buf[16]; uint16_t _WBuf[8]; uint32_t _Ptr; }
 *   +20 : uint32_t _Mysize
 *   +24 : uint32_t _Myres  (< 16 for char, < 8 for uint16 => inline _Buf)
 */
static const char *bs_data_a(uint32_t self) {
    uint32_t res = rd32(self + 24);
    if (res >= 16) {
        uint32_t ptr = rd32(self + 4);
        return ptr ? (const char *)G2H(ptr) : "";
    }
    return (const char *)G2H(self + 4);
}
static uint32_t bs_data_a_va(uint32_t self) {
    return rd32(self + 24) >= 16 ? rd32(self + 4) : (self + 4);
}
static void bs_init_a(uint32_t self, const char *s, uint32_t len) {
    wr32(self + 0, 0);
    if (len < 16) {
        if (len) memcpy(G2H(self + 4), s, len);
        wr8(self + 4 + len, 0);
        wr32(self + 20, len);
        wr32(self + 24, 15);
    } else {
        uint32_t cap = (len | 15u);
        uint32_t buf = tm_heap_alloc(tm_heap_process(), 0, cap + 1);
        memcpy(G2H(buf), s, len);
        wr8(buf + len, 0);
        wr32(self + 4, buf);
        wr32(self + 20, len);
        wr32(self + 24, cap);
    }
}
static void bs_free_a(uint32_t self) {
    uint32_t res = rd32(self + 24);
    if (res >= 16) {
        uint32_t ptr = rd32(self + 4);
        if (ptr) tm_heap_free(tm_heap_process(), 0, ptr);
    }
    wr32(self + 20, 0);
    wr32(self + 24, 15);
    wr8(self + 4, 0);
}
static void bs_assign_a(uint32_t self, const char *s, uint32_t len) {
    /* copy first in case s aliases self */
    char *tmp = malloc(len + 1);
    if (len) memcpy(tmp, s, len);
    tmp[len] = 0;
    bs_free_a(self);
    bs_init_a(self, tmp, len);
    free(tmp);
}

static uint32_t bs_data_w_va(uint32_t self) {
    return rd32(self + 24) >= 8 ? rd32(self + 4) : (self + 4);
}
static void bs_init_w(uint32_t self, const uint16_t *s, uint32_t len) {
    wr32(self + 0, 0);
    if (len < 8) {
        if (len) memcpy(G2H(self + 4), s, (size_t)len * 2);
        wr16(self + 4 + len * 2, 0);
        wr32(self + 20, len);
        wr32(self + 24, 7);
    } else {
        uint32_t cap = (len | 7u);
        uint32_t buf = tm_heap_alloc(tm_heap_process(), 0, (cap + 1) * 2);
        memcpy(G2H(buf), s, (size_t)len * 2);
        wr16(buf + len * 2, 0);
        wr32(self + 4, buf);
        wr32(self + 20, len);
        wr32(self + 24, cap);
    }
}
static void bs_free_w(uint32_t self) {
    uint32_t res = rd32(self + 24);
    if (res >= 8) {
        uint32_t ptr = rd32(self + 4);
        if (ptr) tm_heap_free(tm_heap_process(), 0, ptr);
    }
    wr32(self + 20, 0);
    wr32(self + 24, 7);
    wr16(self + 4, 0);
}

/* basic_string<char> methods */
static void shim_bs_a_ctor_cstr(void) {
    uint32_t self = g_ecx;
    const char *s = ARGS(0);
    bs_init_a(self, s ? s : "", s ? (uint32_t)strlen(s) : 0);
    RET(self, 1);
}
static void shim_bs_a_ctor_copy(void) {
    uint32_t self = g_ecx, other = ARG(0);
    bs_init_a(self, bs_data_a(other), rd32(other + 20));
    RET(self, 1);
}
static void shim_bs_a_dtor(void) { bs_free_a(g_ecx); RET(0, 0); }
static void shim_bs_a_c_str(void) { RET(bs_data_a_va(g_ecx), 0); }
static void shim_bs_a_size(void)  { RET(rd32(g_ecx + 20), 0); }
static void shim_bs_a_find(void) {
    uint32_t self = g_ecx, other = ARG(0), pos = ARG(1);
    const char *hay = bs_data_a(self); uint32_t hlen = rd32(self + 20);
    const char *ndl = bs_data_a(other); uint32_t nlen = rd32(other + 20);
    if (pos > hlen || nlen > hlen - pos) RET(0xFFFFFFFFu, 2);
    if (nlen == 0) RET(pos, 2);
    for (uint32_t i = pos; i + nlen <= hlen; i++) {
        if (!memcmp(hay + i, ndl, nlen)) RET(i, 2);
    }
    RET(0xFFFFFFFFu, 2);
}
static void shim_bs_a_replace(void) {
    uint32_t self = g_ecx, pos = ARG(0), cnt = ARG(1), other = ARG(2);
    const char *s = bs_data_a(self); uint32_t slen = rd32(self + 20);
    const char *r = bs_data_a(other); uint32_t rlen = rd32(other + 20);
    if (pos > slen) pos = slen;
    if (cnt > slen - pos) cnt = slen - pos;
    uint32_t nlen = slen - cnt + rlen;
    char *buf = malloc(nlen + 1);
    if (pos) memcpy(buf, s, pos);
    if (rlen) memcpy(buf + pos, r, rlen);
    if (slen - pos - cnt) memcpy(buf + pos + rlen, s + pos + cnt, slen - pos - cnt);
    buf[nlen] = 0;
    bs_assign_a(self, buf, nlen);
    free(buf);
    RET(self, 3);
}
static void shim_bs_a_substr(void) {
    uint32_t self = g_ecx, sret = ARG(0), pos = ARG(1), cnt = ARG(2);
    const char *s = bs_data_a(self); uint32_t slen = rd32(self + 20);
    if (pos > slen) pos = slen;
    if (cnt > slen - pos) cnt = slen - pos;
    bs_init_a(sret, s + pos, cnt);
    RET(sret, 3);
}
/* basic_string<uint16_t> methods */
static void shim_bs_w_dtor(void)  { bs_free_w(g_ecx); RET(0, 0); }
static void shim_bs_w_c_str(void) { RET(bs_data_w_va(g_ecx), 0); }

/* ---------------------------------------------------------------- char_traits<char / uint16_t> (cdecl) */
static void shim_ct_a_length(void) { const char *s = ARGS(0); RETC(s ? (uint32_t)strlen(s) : 0); }
static void shim_ct_a_compare(void) { RETC((uint32_t)memcmp(G2H(ARG(0)), G2H(ARG(1)), ARG(2))); }
static void shim_ct_a_find(void) {
    uint32_t p = ARG(0), n = ARG(1), chp = ARG(2);
    uint8_t ch = rd8(chp);
    void *r = n ? memchr(G2H(p), ch, n) : NULL;
    RETC(r ? H2G(r) : 0);
}
static void shim_ct_a_assign_n(void) { uint32_t p = ARG(0); if (ARG(1)) memset(G2H(p), (int)(ARG(2) & 0xFF), ARG(1)); RETC(p); }
static void shim_ct_a_assign_1(void) { wr8(ARG(0), rd8(ARG(1))); RETC(0); }
static void shim_ct_a_copy_s(void) {
    uint32_t d = ARG(0), s = ARG(2), n = ARG(3);
    if (n) memmove(G2H(d), G2H(s), n);
    RETC(d);
}
static void shim_ct_a_move_s(void) { shim_ct_a_copy_s(); }
static void shim_ct_a_eq(void)     { RETC(rd8(ARG(0)) == rd8(ARG(1)) ? 1 : 0); }
static void shim_ct_a_eq_int(void) { RETC(rd32(ARG(0)) == rd32(ARG(1)) ? 1 : 0); }
static void shim_ct_a_eof(void)    { RETC(0xFFFFFFFFu); }

static void shim_ct_w_length(void) { RETC((uint32_t)tm_wcslen(ARG(0))); }
static void shim_ct_w_compare(void) {
    uint32_t a = ARG(0), b = ARG(1), n = ARG(2);
    for (uint32_t i = 0; i < n; i++) {
        uint16_t ca = rd16(a + 2 * i), cb = rd16(b + 2 * i);
        if (ca != cb) RETC(ca < cb ? (uint32_t)-1 : 1u);
    }
    RETC(0);
}
static void shim_ct_w_find(void) {
    uint32_t p = ARG(0), n = ARG(1), chp = ARG(2);
    uint16_t ch = rd16(chp);
    for (uint32_t i = 0; i < n; i++) if (rd16(p + 2 * i) == ch) RETC(p + 2 * i);
    RETC(0);
}
static void shim_ct_w_assign_n(void) {
    uint32_t p = ARG(0), n = ARG(1); uint16_t c = (uint16_t)ARG(2);
    for (uint32_t i = 0; i < n; i++) wr16(p + 2 * i, c);
    RETC(p);
}
static void shim_ct_w_assign_1(void) { wr16(ARG(0), rd16(ARG(1))); RETC(0); }
static void shim_ct_w_copy_s(void) {
    uint32_t d = ARG(0), s = ARG(2), n = ARG(3);
    if (n) memmove(G2H(d), G2H(s), (size_t)n * 2);
    RETC(d);
}
static void shim_ct_w_move_s(void) { shim_ct_w_copy_s(); }
static void shim_ct_w_eq_int(void) { RETC(rd16(ARG(0)) == rd16(ARG(1)) ? 1 : 0); }
static void shim_ct_w_eof(void)    { RETC(0xFFFFu); }

static void shim_xlen(void) { tm_fatal("MSVCP80!_String_base::_Xlen from %08X", g_cur_func); }
static void shim_xran(void) { tm_fatal("MSVCP80!_String_base::_Xran from %08X", g_cur_func); }
static void shim_uncaught_exception(void) { RETC(0); }
static void shim_flt_epsilon(void) { RETC_ST0((double)FLT_EPSILON); }

/* ---------------------------------------------------------------- stringstream / ios_base / streambuf */
#define MAX_STREAMS 256
typedef struct {
    int used;
    int is_wide;
    char *buf_a;
    size_t len_a, cap_a, pos_a;
    uint16_t *buf_w;
    size_t len_w, cap_w, pos_w;
    uint32_t guest_buf_a;
    size_t guest_cap_a;
    int32_t state;
    int32_t flags;
    int32_t width;
    uint16_t fill_ch;
} fc2_stream;

static fc2_stream g_streams[MAX_STREAMS];
static pthread_mutex_t g_stream_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_vbtable_0 = 0; /* { 0, 16 } */
static uint32_t g_vbtable_8 = 0; /* { 0, 8 } */

static uint32_t stream_alloc(int is_wide) {
    pthread_mutex_lock(&g_stream_mu);
    for (int i = 1; i < MAX_STREAMS; i++) {
        if (!g_streams[i].used) {
            memset(&g_streams[i], 0, sizeof g_streams[i]);
            g_streams[i].used = 1;
            g_streams[i].is_wide = is_wide;
            g_streams[i].flags = 0x201; /* skipws | dec */
            g_streams[i].fill_ch = ' ';
            pthread_mutex_unlock(&g_stream_mu);
            return (uint32_t)i;
        }
    }
    pthread_mutex_unlock(&g_stream_mu);
    tm_fatal("fc2_msvcp80: out of stream slots");
}
static fc2_stream *stream_from_obj(uint32_t obj) {
    if (!obj) return NULL;
    /* Works for stream(+0), ostream(+8), basic_ios(+16), and streambuf(+32): handle_id is ALWAYS at +4! */
    uint32_t id = rd32(obj + 4);
    if (id == 0 || id >= MAX_STREAMS || !g_streams[id].used) return NULL;
    return &g_streams[id];
}
static void stream_stamp(uint32_t self, uint32_t id) {
    /* +0: stream / istream / ostringstream */
    wr32(self + 0, g_vbtable_0);
    wr32(self + 4, id);
    /* +8: ostream subobject (for basic_stringstream) */
    wr32(self + 8, g_vbtable_8);
    wr32(self + 12, id);
    /* +16: basic_ios subobject */
    wr32(self + 16, 0x5354524Du);
    wr32(self + 20, id);
    wr32(self + 24, self + 32); /* rdbuf */
    /* +32: basic_streambuf subobject */
    wr32(self + 32, 0x53425546u);
    wr32(self + 36, id);
}
static void stream_append_a(fc2_stream *st, const char *s, size_t n) {
    if (!st || !n) return;
    if (st->len_a + n + 1 > st->cap_a) {
        size_t nc = st->cap_a ? st->cap_a * 2 : 64;
        while (nc < st->len_a + n + 1) nc *= 2;
        st->buf_a = realloc(st->buf_a, nc);
        st->cap_a = nc;
    }
    memcpy(st->buf_a + st->len_a, s, n);
    st->len_a += n;
    st->buf_a[st->len_a] = 0;
}
static void stream_append_w(fc2_stream *st, const uint16_t *s, size_t n) {
    if (!st || !n) return;
    if (st->len_w + n + 1 > st->cap_w) {
        size_t nc = st->cap_w ? st->cap_w * 2 : 64;
        while (nc < st->len_w + n + 1) nc *= 2;
        st->buf_w = realloc(st->buf_w, nc * 2);
        st->cap_w = nc;
    }
    memcpy(st->buf_w + st->len_w, s, n * 2);
    st->len_w += n;
    st->buf_w[st->len_w] = 0;
}
static void stream_append_w_ascii(fc2_stream *st, const char *s) {
    size_t n = strlen(s);
    uint16_t tmp[128];
    while (n > 0) {
        size_t k = n > 128 ? 128 : n;
        for (size_t i = 0; i < k; i++) tmp[i] = (uint8_t)s[i];
        stream_append_w(st, tmp, k);
        s += k; n -= k;
    }
}
static void stream_free(uint32_t self) {
    uint32_t id = rd32(self + 4);
    pthread_mutex_lock(&g_stream_mu);
    if (id > 0 && id < MAX_STREAMS && g_streams[id].used) {
        free(g_streams[id].buf_a);
        free(g_streams[id].buf_w);
        if (g_streams[id].guest_buf_a) tm_gfree(g_streams[id].guest_buf_a);
        memset(&g_streams[id], 0, sizeof g_streams[id]);
    }
    pthread_mutex_unlock(&g_stream_mu);
}

/* Constructors (note MSVC virtual-base hidden `is_most_derived` extra arg!) */
static void shim_oss_a_ctor(void) {
    uint32_t self = g_ecx;
    uint32_t id = stream_alloc(0);
    stream_stamp(self, id);
    RET(self, 2); /* (openmode, is_most_derived) */
}
static void shim_iss_a_ctor(void) {
    uint32_t self = g_ecx, str_va = ARG(0);
    uint32_t id = stream_alloc(0);
    stream_stamp(self, id);
    if (str_va) stream_append_a(&g_streams[id], bs_data_a(str_va), rd32(str_va + 20));
    RET(self, 3); /* (const string&, openmode, is_most_derived) */
}
static void shim_ss_w_ctor(void) {
    uint32_t self = g_ecx;
    uint32_t id = stream_alloc(1);
    stream_stamp(self, id);
    RET(self, 2); /* (openmode, is_most_derived) */
}
static void shim_stream_vbase_dtor(void) { stream_free(g_ecx); RET(0, 0); }

/* str() getters and setters */
static void shim_oss_a_str_get(void) {
    uint32_t self = g_ecx, sret = ARG(0);
    fc2_stream *st = stream_from_obj(self);
    bs_init_a(sret, (st && st->buf_a) ? st->buf_a : "", st ? (uint32_t)st->len_a : 0);
    RET(sret, 1);
}
static void shim_oss_a_str_set(void) {
    uint32_t self = g_ecx, str_va = ARG(0);
    fc2_stream *st = stream_from_obj(self);
    if (st) {
        st->len_a = 0; st->pos_a = 0; st->state = 0;
        if (str_va) stream_append_a(st, bs_data_a(str_va), rd32(str_va + 20));
    }
    RET(0, 1);
}
static void shim_ss_w_str_get(void) {
    uint32_t self = g_ecx, sret = ARG(0);
    fc2_stream *st = stream_from_obj(self);
    bs_init_w(sret, (st && st->buf_w) ? st->buf_w : (const uint16_t *)L"", st ? (uint32_t)st->len_w : 0);
    RET(sret, 1);
}

/* Stream operators << and >> */
static void shim_os_a_shl_string(void) { /* cdecl: operator<<(ostream&, const string&) */
    uint32_t os = ARG(0), s = ARG(1);
    fc2_stream *st = stream_from_obj(os);
    if (st && s) stream_append_a(st, bs_data_a(s), rd32(s + 20));
    RETC(os);
}
static void shim_os_a_shl_u16(void) {
    uint32_t self = g_ecx; char tmp[32];
    snprintf(tmp, sizeof tmp, "%u", (unsigned)(uint16_t)ARG(0));
    stream_append_a(stream_from_obj(self), tmp, strlen(tmp));
    RET(self, 1);
}
static void shim_os_a_shl_u32(void) {
    uint32_t self = g_ecx; char tmp[32];
    fc2_stream *st = stream_from_obj(self);
    int hex = st && (st->flags & 0x800);
    snprintf(tmp, sizeof tmp, hex ? "%x" : "%u", (unsigned)ARG(0));
    stream_append_a(st, tmp, strlen(tmp));
    RET(self, 1);
}
static void shim_os_a_shl_manip(void) {
    uint32_t self = g_ecx, fn = ARG(0);
    if (fn) {
        uint32_t r = tm_call_guest(fn, 1, self);
        RET(r ? r : self, 1);
    }
    RET(self, 1);
}
static void shim_os_w_shl_i32(void) {
    uint32_t self = g_ecx; char tmp[32];
    snprintf(tmp, sizeof tmp, "%d", (int32_t)ARG(0));
    stream_append_w_ascii(stream_from_obj(self), tmp);
    RET(self, 1);
}
static void shim_os_w_shl_u32(void) {
    uint32_t self = g_ecx; char tmp[32];
    fc2_stream *st = stream_from_obj(self);
    int hex = st && (st->flags & 0x800);
    snprintf(tmp, sizeof tmp, hex ? "%x" : "%u", (unsigned)ARG(0));
    stream_append_w_ascii(st, tmp);
    RET(self, 1);
}
static void shim_is_a_shr_u32(void) {
    uint32_t self = g_ecx, out_va = ARG(0);
    fc2_stream *st = stream_from_obj(self);
    if (st && st->buf_a && st->pos_a < st->len_a) {
        const char *p = st->buf_a + st->pos_a;
        while (*p && isspace((unsigned char)*p)) p++;
        char *end = NULL;
        unsigned long v = strtoul(p, &end, (st->flags & 0x800) ? 16 : 10);
        if (end && end != p) {
            if (out_va) wr32(out_va, (uint32_t)v);
            st->pos_a = (size_t)(end - st->buf_a);
            if (st->pos_a >= st->len_a) st->state |= 1; /* eofbit */
        } else {
            st->state |= 2; /* failbit */
        }
    } else if (st) {
        st->state |= 3; /* eofbit | failbit */
    }
    RET(self, 1);
}
static void shim_endl_a(void) { /* cdecl */
    uint32_t os = ARG(0);
    stream_append_a(stream_from_obj(os), "\n", 1);
    RETC(os);
}

/* basic_ios / ios_base / basic_streambuf methods */
static void shim_ios_rdbuf(void) { RET(g_ecx ? rd32(g_ecx + 8) : 0, 0); } /* basic_ios+8 == self+24 == rdbuf */
static void shim_ios_tie(void)   { RET(0, 0); }
static void shim_ios_clear(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (st) st->state = (int32_t)ARG(0);
    RET(0, 2); /* (iostate, bool reraise) */
}
static void shim_ios_setstate(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (st) st->state |= (int32_t)ARG(0);
    RET(0, 2); /* (iostate, bool reraise) */
}
static void shim_ios_good(void)  { fc2_stream *st = stream_from_obj(g_ecx); RET((st && st->state == 0) ? 1 : 0, 0); }
static void shim_ios_flags(void) { fc2_stream *st = stream_from_obj(g_ecx); RET(st ? (uint32_t)st->flags : 0, 0); }
static void shim_ios_fill_w(void){ fc2_stream *st = stream_from_obj(g_ecx); RET(st ? (uint32_t)st->fill_ch : (uint32_t)' ', 0); }
static void shim_ios_fill_a(void){ fc2_stream *st = stream_from_obj(g_ecx); RET(st ? (uint32_t)(uint8_t)st->fill_ch : (uint32_t)' ', 0); }
static void shim_ios_width_get(void) { fc2_stream *st = stream_from_obj(g_ecx); RET(st ? (uint32_t)st->width : 0, 0); }
static void shim_ios_width_get64(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    int64_t w = st ? (int64_t)st->width : 0;
    g_eax = (uint32_t)w; g_edx = (uint32_t)((uint64_t)w >> 32); g_esp += 4u;
}
static void shim_ios_width_set(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    int32_t old = st ? st->width : 0;
    if (st) st->width = (int32_t)ARG(0);
    RET((uint32_t)old, 1);
}
static void shim_ios_width_set64(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    int64_t old = st ? (int64_t)st->width : 0;
    if (st) st->width = (int32_t)ARG(0);
    g_eax = (uint32_t)old; g_edx = (uint32_t)((uint64_t)old >> 32); g_esp += 12u; /* ret + int64 arg */
}
/* MSVC 2010 streambuf guest buffer bridge. The host stringstream remains
 * authoritative; a guest mirror is refreshed on pointer access and committed
 * when the put pointer advances. */
static void stream_guest_a_ensure(fc2_stream *st, size_t need) {
    if (!st) return;
    if (need < 64) need = 64;
    if (st->guest_cap_a < need) {
        size_t cap = st->guest_cap_a ? st->guest_cap_a : 64;
        while (cap < need) cap *= 2;
        uint32_t p = tm_galloc((uint32_t)cap);
        if (st->guest_buf_a) tm_gfree(st->guest_buf_a);
        st->guest_buf_a = p;
        st->guest_cap_a = cap;
    }
    if (st->guest_buf_a) {
        if (st->len_a) memcpy(G2H(st->guest_buf_a), st->buf_a, st->len_a);
        wr8(st->guest_buf_a + (uint32_t)st->len_a, 0);
    }
}
static void stream_guest_a_commit(fc2_stream *st) {
    if (!st || !st->guest_buf_a) return;
    size_t need = st->len_a + 1;
    if (need > st->cap_a) {
        size_t cap = st->cap_a ? st->cap_a : 64;
        while (cap < need) cap *= 2;
        st->buf_a = realloc(st->buf_a, cap);
        st->cap_a = cap;
    }
    if (st->len_a) memcpy(st->buf_a, G2H(st->guest_buf_a), st->len_a);
    st->buf_a[st->len_a] = 0;
}
static void shim_sb_setbuf(void) { RET(g_ecx, 3); }
static void shim_sb_sync(void) { stream_guest_a_commit(stream_from_obj(g_ecx)); RET(0, 0); }
static void shim_sb_imbue(void) { RET(0, 1); }
static void shim_sb_gptr(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (!st) RET(0, 0);
    stream_guest_a_ensure(st, st->len_a + 1);
    RET(st->guest_buf_a ? st->guest_buf_a + (uint32_t)st->pos_a : 0, 0);
}
static void shim_sb_pptr(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (!st) RET(0, 0);
    stream_guest_a_commit(st);
    stream_guest_a_ensure(st, st->len_a + 1);
    RET(st->guest_buf_a ? st->guest_buf_a + (uint32_t)st->len_a : 0, 0);
}
static void shim_sb_pbump(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (st) {
        int32_t n = (int32_t)ARG(0);
        if (n < 0 && (size_t)(-n) > st->len_a) st->len_a = 0;
        else st->len_a = (size_t)((int64_t)st->len_a + n);
        stream_guest_a_commit(st);
        stream_guest_a_ensure(st, st->len_a + 1);
    }
    RET(0, 1);
}
static void shim_sb_gbump(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (st) {
        int32_t n = (int32_t)ARG(0);
        if (n < 0 && (size_t)(-n) > st->pos_a) st->pos_a = 0;
        else st->pos_a = (size_t)((int64_t)st->pos_a + n);
        if (st->pos_a > st->len_a) st->pos_a = st->len_a;
    }
    RET(0, 1);
}
static void shim_sb_pninc(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (!st) RET(0, 0);
    stream_guest_a_ensure(st, st->len_a + 2);
    uint32_t p = st->guest_buf_a ? st->guest_buf_a + (uint32_t)st->len_a : 0;
    st->len_a++;
    RET(p, 0);
}
static void shim_sb_xsputn64(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint32_t src = ARG(0);
    uint64_t count = (uint64_t)ARG(1) | ((uint64_t)ARG(2) << 32);
    if (count > 0x7FFFFFFFu) count = 0x7FFFFFFFu;
    if (st) {
        stream_guest_a_commit(st);
        if (src && count) stream_append_a(st, (const char *)G2H(src), (size_t)count);
        stream_guest_a_ensure(st, st->len_a + 1);
    }
    RET64(count, 3);
}
static void shim_sb_xsgetn64(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint32_t dst = ARG(0);
    uint64_t count = (uint64_t)ARG(1) | ((uint64_t)ARG(2) << 32);
    if (count > 0x7FFFFFFFu) count = 0x7FFFFFFFu;
    uint32_t got = 0;
    if (st && dst && st->buf_a && st->pos_a < st->len_a) {
        size_t avail = st->len_a - st->pos_a;
        got = (uint32_t)(count < avail ? count : avail);
        if (got) memcpy(G2H(dst), st->buf_a + st->pos_a, got);
        st->pos_a += got;
    }
    RET64(got, 3);
}
static void shim_sb_showmanyc64(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint64_t n = st && st->len_a > st->pos_a ? st->len_a - st->pos_a : 0;
    RET64(n, 0);
}
static void shim_sb_uflow(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    if (!st || !st->buf_a || st->pos_a >= st->len_a) RET(0xFFFFFFFFu, 0);
    RET((uint8_t)st->buf_a[st->pos_a++], 0);
}
static void shim_sb_ctor(void) { RET(g_ecx, 0); }
static void shim_sb_dtor(void) { RET(0, 0); }
static void shim_ios_ctor(void) { RET(g_ecx, 0); }
static void shim_ios_dtor(void) { RET(0, 0); }
static void shim_ostream_ctor(void) {
    uint32_t self = g_ecx;
    if (self) wr32(self + 24, ARG(0)); /* basic_ios::rdbuf subobject */
    RET(self, 2);
}
static void shim_ostream_dtor(void) { RET(0, 0); }
static void shim_container_ctor(void) { RET(g_ecx, 0); }
static void shim_container_dtor(void) { RET(0, 0); }
static void shim_container_orphan(void) { RET(0, 0); }
static void shim_flt_max(void) { RETC_ST0((double)FLT_MAX); }

static void shim_lockit_ctor(void) { RET(g_ecx, 1); }
static void shim_lockit_dtor(void) { RET(0, 0); }
static void shim_xlength_error(void) { TM_WARN("MSVCP100!_Xlength_error(%s)", ARGS(0) ? ARGS(0) : ""); RETC(0); }
static void shim_xout_of_range(void) { TM_WARN("MSVCP100!_Xout_of_range(%s)", ARGS(0) ? ARGS(0) : ""); RETC(0); }
static void shim_sb_a_sputn64(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint32_t p = ARG(0), n = ARG(1);
    if (st && p && n) stream_append_a(st, (const char *)G2H(p), n);
    g_eax = n; g_edx = 0; g_esp += 16u; /* ret + ptr + int64 */
}
static void shim_os_flush(void) { RET(g_ecx, 0); }
static void shim_os_osfx(void)  { RET(0, 0); }
static void shim_sb_lock(void)  { RET(0, 0); }
static void shim_sb_unlock(void){ RET(0, 0); }
static void shim_sb_a_sputc(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    char c = (char)ARG(0);
    if (st) stream_append_a(st, &c, 1);
    RET((uint8_t)c, 1);
}
static void shim_sb_w_sputc(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint16_t c = (uint16_t)ARG(0);
    if (st) stream_append_w(st, &c, 1);
    RET(c, 1);
}
static void shim_sb_a_sputn(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint32_t p = ARG(0), n = ARG(1);
    if (st && p && n) stream_append_a(st, (const char *)G2H(p), n);
    RET(n, 2);
}
static void shim_sb_w_sputn(void) {
    fc2_stream *st = stream_from_obj(g_ecx);
    uint32_t p = ARG(0), n = ARG(1);
    if (st && p && n) stream_append_w(st, (const uint16_t *)G2H(p), n);
    RET(n, 2);
}

#define P(sym, fn) { "msvcp80.dll", sym, fn }, { "msvcp100.dll", sym, fn }
#define P100(sym, fn) { "msvcp100.dll", sym, fn }
static const tm_shim_def msvcp80_shims[] = {
    /* MSVC10 streambuf / iostream / container surface used by FC3.dll */
    P100("?setbuf@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEPAV12@PAD_J@Z", shim_sb_setbuf),
    P100("?sync@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ", shim_sb_sync),
    P100("?imbue@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEXABVlocale@2@@Z", shim_sb_imbue),
    P100("?gptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IBEPADXZ", shim_sb_gptr),
    P100("?pbump@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAEXH@Z", shim_sb_pbump),
    P100("?gbump@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAEXH@Z", shim_sb_gbump),
    P100("?_Pninc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAEPADXZ", shim_sb_pninc),
    P100("??1?$basic_ostream@DU?$char_traits@D@std@@@std@@UAE@XZ", shim_ostream_dtor),
    P100("??0?$basic_streambuf@DU?$char_traits@D@std@@@std@@IAE@XZ", shim_sb_ctor),
    P100("??1?$basic_ios@DU?$char_traits@D@std@@@std@@UAE@XZ", shim_ios_dtor),
    P100("??0?$basic_ostream@DU?$char_traits@D@std@@@std@@QAE@PAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", shim_ostream_ctor),
    P100("??0?$basic_ios@DU?$char_traits@D@std@@@std@@IAE@XZ", shim_ios_ctor),
    P100("??1_Container_base12@std@@QAE@XZ", shim_container_dtor),
    P100("?_Orphan_all@_Container_base12@std@@QAEXXZ", shim_container_orphan),
    P100("??0_Container_base12@std@@QAE@XZ", shim_container_ctor),
    P100("?_Orphan_all@_Container_base0@std@@QAEXXZ", shim_container_orphan),
    P100("?max@?$numeric_limits@M@std@@SAMXZ", shim_flt_max),
    P100("?pptr@?$basic_streambuf@DU?$char_traits@D@std@@@std@@IBEPADXZ", shim_sb_pptr),
    P100("?xsputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JPBD_J@Z", shim_sb_xsputn64),
    P100("??1?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAE@XZ", shim_sb_dtor),
    P100("?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ", shim_sb_lock),
    P100("?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UAEXXZ", shim_sb_unlock),
    P100("?showmanyc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JXZ", shim_sb_showmanyc64),
    P100("?uflow@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAEHXZ", shim_sb_uflow),
    P100("?xsgetn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@MAE_JPAD_J@Z", shim_sb_xsgetn64),
    /* MSVC10 additions */
    P("??0_Lockit@std@@QAE@H@Z", shim_lockit_ctor),
    P("??1_Lockit@std@@QAE@XZ", shim_lockit_dtor),
    P("?_Xlength_error@std@@YAXPBD@Z", shim_xlength_error),
    P("?_Xout_of_range@std@@YAXPBD@Z", shim_xout_of_range),
    P("?fill@?$basic_ios@DU?$char_traits@D@std@@@std@@QBEDXZ", shim_ios_fill_a),
    P("?width@ios_base@std@@QBE_JXZ", shim_ios_width_get64),
    P("?width@ios_base@std@@QAE_J_J@Z", shim_ios_width_set64),
    P("?sputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAE_JPBD_J@Z", shim_sb_a_sputn64),
    /* basic_string<char> & <uint16_t> */
    P("??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@PBD@Z", shim_bs_a_ctor_cstr),
    P("??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@ABV01@@Z", shim_bs_a_ctor_copy),
    P("??1?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@XZ", shim_bs_a_dtor),
    P("?c_str@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBEPBDXZ", shim_bs_a_c_str),
    P("?size@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBEIXZ", shim_bs_a_size),
    P("?find@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBEIABV12@I@Z", shim_bs_a_find),
    P("?replace@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV12@IIABV12@@Z", shim_bs_a_replace),
    P("?substr@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBE?AV12@II@Z", shim_bs_a_substr),
    P("??1?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QAE@XZ", shim_bs_w_dtor),
    P("?c_str@?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QBEPBGXZ", shim_bs_w_c_str),
    /* char_traits<char> */
    P("?length@?$char_traits@D@std@@SAIPBD@Z", shim_ct_a_length),
    P("?compare@?$char_traits@D@std@@SAHPBD0I@Z", shim_ct_a_compare),
    P("?find@?$char_traits@D@std@@SAPBDPBDIABD@Z", shim_ct_a_find),
    P("?assign@?$char_traits@D@std@@SAPADPADID@Z", shim_ct_a_assign_n),
    P("?assign@?$char_traits@D@std@@SAXAADABD@Z", shim_ct_a_assign_1),
    P("?_Copy_s@?$char_traits@D@std@@SAPADPADIPBDI@Z", shim_ct_a_copy_s),
    P("?_Move_s@?$char_traits@D@std@@SAPADPADIPBDI@Z", shim_ct_a_move_s),
    P("?eq@?$char_traits@D@std@@SA_NABD0@Z", shim_ct_a_eq),
    P("?eq_int_type@?$char_traits@D@std@@SA_NABH0@Z", shim_ct_a_eq_int),
    P("?eof@?$char_traits@D@std@@SAHXZ", shim_ct_a_eof),
    /* char_traits<uint16_t> */
    P("?length@?$char_traits@G@std@@SAIPBG@Z", shim_ct_w_length),
    P("?compare@?$char_traits@G@std@@SAHPBG0I@Z", shim_ct_w_compare),
    P("?find@?$char_traits@G@std@@SAPBGPBGIABG@Z", shim_ct_w_find),
    P("?assign@?$char_traits@G@std@@SAPAGPAGIG@Z", shim_ct_w_assign_n),
    P("?assign@?$char_traits@G@std@@SAXAAGABG@Z", shim_ct_w_assign_1),
    P("?_Copy_s@?$char_traits@G@std@@SAPAGPAGIPBGI@Z", shim_ct_w_copy_s),
    P("?_Move_s@?$char_traits@G@std@@SAPAGPAGIPBGI@Z", shim_ct_w_move_s),
    P("?eq_int_type@?$char_traits@G@std@@SA_NABG0@Z", shim_ct_w_eq_int),
    P("?eof@?$char_traits@G@std@@SAGXZ", shim_ct_w_eof),
    /* misc STL */
    P("?_Xlen@_String_base@std@@SAXXZ", shim_xlen),
    P("?_Xran@_String_base@std@@SAXXZ", shim_xran),
    P("?uncaught_exception@std@@YA_NXZ", shim_uncaught_exception),
    P("?epsilon@?$numeric_limits@M@std@@SAMXZ", shim_flt_epsilon),
    P("?endl@std@@YAAAV?$basic_ostream@DU?$char_traits@D@std@@@1@AAV21@@Z", shim_endl_a),
    /* stringstreams */
    P("??0?$basic_ostringstream@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@H@Z", shim_oss_a_ctor),
    P("??0?$basic_istringstream@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@ABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@1@H@Z", shim_iss_a_ctor),
    P("??0?$basic_stringstream@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QAE@H@Z", shim_ss_w_ctor),
    P("??_D?$basic_ostringstream@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEXXZ", shim_stream_vbase_dtor),
    P("??_D?$basic_istringstream@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEXXZ", shim_stream_vbase_dtor),
    P("??_D?$basic_stringstream@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QAEXXZ", shim_stream_vbase_dtor),
    P("?str@?$basic_ostringstream@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBE?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@XZ", shim_oss_a_str_get),
    P("?str@?$basic_ostringstream@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEXABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@@Z", shim_oss_a_str_set),
    P("?str@?$basic_stringstream@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QBE?AV?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@2@XZ", shim_ss_w_str_get),
    /* stream operators */
    P("??$?6DU?$char_traits@D@std@@V?$allocator@D@1@@std@@YAAAV?$basic_ostream@DU?$char_traits@D@std@@@0@AAV10@ABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@@Z", shim_os_a_shl_string),
    P("??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV01@G@Z", shim_os_a_shl_u16),
    P("??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV01@K@Z", shim_os_a_shl_u32),
    P("??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV01@P6AAAV01@AAV01@@Z@Z", shim_os_a_shl_manip),
    P("??6?$basic_ostream@GU?$char_traits@G@std@@@std@@QAEAAV01@J@Z", shim_os_w_shl_i32),
    P("??6?$basic_ostream@GU?$char_traits@G@std@@@std@@QAEAAV01@K@Z", shim_os_w_shl_u32),
    P("??5?$basic_istream@DU?$char_traits@D@std@@@std@@QAEAAV01@AAK@Z", shim_is_a_shr_u32),
    /* basic_ios / ios_base / streambuf */
    P("?rdbuf@?$basic_ios@DU?$char_traits@D@std@@@std@@QBEPAV?$basic_streambuf@DU?$char_traits@D@std@@@2@XZ", shim_ios_rdbuf),
    P("?rdbuf@?$basic_ios@GU?$char_traits@G@std@@@std@@QBEPAV?$basic_streambuf@GU?$char_traits@G@std@@@2@XZ", shim_ios_rdbuf),
    P("?tie@?$basic_ios@DU?$char_traits@D@std@@@std@@QBEPAV?$basic_ostream@DU?$char_traits@D@std@@@2@XZ", shim_ios_tie),
    P("?tie@?$basic_ios@GU?$char_traits@G@std@@@std@@QBEPAV?$basic_ostream@GU?$char_traits@G@std@@@2@XZ", shim_ios_tie),
    P("?clear@?$basic_ios@DU?$char_traits@D@std@@@std@@QAEXH_N@Z", shim_ios_clear),
    P("?setstate@?$basic_ios@DU?$char_traits@D@std@@@std@@QAEXH_N@Z", shim_ios_setstate),
    P("?setstate@?$basic_ios@GU?$char_traits@G@std@@@std@@QAEXH_N@Z", shim_ios_setstate),
    P("?good@ios_base@std@@QBE_NXZ", shim_ios_good),
    P("?flags@ios_base@std@@QBEHXZ", shim_ios_flags),
    P("?fill@?$basic_ios@GU?$char_traits@G@std@@@std@@QBEGXZ", shim_ios_fill_w),
    P("?width@ios_base@std@@QBEHXZ", shim_ios_width_get),
    P("?width@ios_base@std@@QAEHH@Z", shim_ios_width_set),
    P("?flush@?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEAAV12@XZ", shim_os_flush),
    P("?flush@?$basic_ostream@GU?$char_traits@G@std@@@std@@QAEAAV12@XZ", shim_os_flush),
    P("?_Osfx@?$basic_ostream@DU?$char_traits@D@std@@@std@@QAEXXZ", shim_os_osfx),
    P("?_Osfx@?$basic_ostream@GU?$char_traits@G@std@@@std@@QAEXXZ", shim_os_osfx),
    P("?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEXXZ", shim_sb_lock),
    P("?_Lock@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEXXZ", shim_sb_lock),
    P("?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEXXZ", shim_sb_unlock),
    P("?_Unlock@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEXXZ", shim_sb_unlock),
    P("?sputc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHD@Z", shim_sb_a_sputc),
    P("?sputc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEGG@Z", shim_sb_w_sputc),
    P("?sputn@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHPBDH@Z", shim_sb_a_sputn),
    P("?sputn@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEHPBGH@Z", shim_sb_w_sputn),
};
#undef P
#undef P100

void fc2_msvcp80_register(void) {
    tm_register_shims(msvcp80_shims, sizeof msvcp80_shims / sizeof msvcp80_shims[0]);
    g_vbtable_0 = tm_galloc(8); wr32(g_vbtable_0, 0); wr32(g_vbtable_0 + 4, 16);
    g_vbtable_8 = tm_galloc(8); wr32(g_vbtable_8, 0); wr32(g_vbtable_8 + 4, 8);
    uint32_t npos_va = tm_galloc(4);
    wr32(npos_va, 0xFFFFFFFFu);
    tm_register_data_import("msvcp80.dll",
        "?npos@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@2IB", npos_va);
    tm_register_data_import("msvcp100.dll",
        "?npos@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@2IB", npos_va);
    uint32_t badoff_va = tm_galloc(8);
    memset(G2H(badoff_va), 0xFF, 8); /* std::streamoff _BADOFF == -1 */
    tm_register_data_import("msvcp100.dll", "?_BADOFF@std@@3_JB", badoff_va);
    /* std::cout object for MSVCP100.dll */
    uint32_t cout_va = tm_galloc(128);
    memset(G2H(cout_va), 0, 128);
    stream_stamp(cout_va, stream_alloc(0));
    tm_register_data_import("msvcp100.dll",
        "?cout@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A", cout_va);
}
