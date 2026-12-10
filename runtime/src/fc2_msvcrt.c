/*
 * fc2_msvcrt.c - Clean-room MSVCR80.dll (MSVC 8.0 CRT) shim implementation for Far Cry 2.
 * Covers all 207 MSVCR80.dll imports used by FarCry2.exe and Dunia.dll.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <wctype.h>
#include <math.h>
#include <float.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <utime.h>
#include <pthread.h>
#include <locale.h>

uint32_t tm_create_thread(uint32_t stack_size, uint32_t start, uint32_t param, uint32_t flags, uint32_t *tid_out);
void     tm_exit_thread(uint32_t code) __attribute__((noreturn));

static inline double arg_f64(int n) {
    uint64_t lo = ARG(n), hi = ARG(n + 1);
    uint64_t u = lo | (hi << 32);
    double d; memcpy(&d, &u, 8);
    return d;
}
static inline uint64_t arg_u64(int n) {
    return (uint64_t)ARG(n) | ((uint64_t)ARG(n + 1) << 32);
}
#define RETC64(val) do { uint64_t _v = (uint64_t)(val); g_eax = (uint32_t)_v; g_edx = (uint32_t)(_v >> 32); g_esp += 4u; return; } while (0)

/* ---------------------------------------------------------------- errno & CRT globals */
static __thread uint32_t t_errno_va = 0;
static uint32_t g_fmode_va = 0, g_commode_va = 0, g_acmdln_va = 0, g_adjust_fdiv_va = 0, g_sys_nerr_va = 0;
static uint32_t g_crt_rand_seed = 1;
static pthread_mutex_t g_crt_locks[64];
static pthread_once_t g_crt_locks_once = PTHREAD_ONCE_INIT;
static void init_crt_locks(void) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    for (int i = 0; i < 64; i++) pthread_mutex_init(&g_crt_locks[i], &a);
    pthread_mutexattr_destroy(&a);
}
static void set_crt_errno(int e) {
    if (!t_errno_va) t_errno_va = tm_galloc(4);
    wr32(t_errno_va, (uint32_t)e);
}
static void shim__errno(void) {
    if (!t_errno_va) { t_errno_va = tm_galloc(4); wr32(t_errno_va, 0); }
    RETC(t_errno_va);
}
static void shim___p__fmode(void) { RETC(g_fmode_va); }
static void shim___p__commode(void) { RETC(g_commode_va); }
static void shim__lock(void) {
    pthread_once(&g_crt_locks_once, init_crt_locks);
    uint32_t idx = ARG(0) & 63u;
    TM_BLOCKING_BEGIN(); pthread_mutex_lock(&g_crt_locks[idx]); TM_BLOCKING_END();
    RETC(0);
}
static void shim__unlock(void) {
    pthread_once(&g_crt_locks_once, init_crt_locks);
    pthread_mutex_unlock(&g_crt_locks[ARG(0) & 63u]);
    RETC(0);
}
static void shim__encode_pointer(void) { RETC(ARG(0) ^ 0x5A5A5A5Au); }
static void shim__decode_pointer(void) { RETC(ARG(0) ^ 0x5A5A5A5Au); }
static void shim__encoded_null(void)   { RETC(0x5A5A5A5Au); }

/* ---------------------------------------------------------------- CRT startup / lifecycle */
static void shim__initterm(void) {
    uint32_t p = ARG(0), end = ARG(1);
    for (; p < end; p += 4) {
        uint32_t fn = rd32(p);
        if (fn) tm_call_guest(fn, 0);
    }
    RETC(0);
}
static void shim__initterm_e(void) {
    uint32_t p = ARG(0), end = ARG(1);
    for (; p < end; p += 4) {
        uint32_t fn = rd32(p);
        if (fn) {
            uint32_t r = tm_call_guest(fn, 0);
            if (r) RETC(r);
        }
    }
    RETC(0);
}
static void shim__onexit(void) { RETC(ARG(0)); }
static void shim___dllonexit(void) { RETC(ARG(0)); }
static void shim___set_app_type(void) { RETC(0); }
static void shim___setusermatherr(void) { RETC(0); }
static void shim__configthreadlocale(void) { RETC(0); }
static void shim__crt_debugger_hook(void) { RETC(0); }
static void shim__invalid_parameter_noinfo(void) { TM_WARN("MSVCR80!_invalid_parameter_noinfo from %08X", g_cur_func); RETC(0); }
static void shim__invoke_watson(void) { tm_fatal("MSVCR80!_invoke_watson from %08X", g_cur_func); }
static void shim__purecall(void) { tm_fatal("MSVCR80!_purecall from %08X", g_cur_func); }
static void shim__amsg_exit(void) { tm_fatal("MSVCR80!_amsg_exit(%u) from %08X", ARG(0), g_cur_func); }
static void shim_abort(void) { tm_fatal("MSVCR80!abort() from %08X", g_cur_func); }
static void shim_terminate(void) { tm_fatal("MSVCR80!std::terminate() from %08X", g_cur_func); }
static void shim__cexit(void) { RETC(0); }
static void shim_exit(void) {
    int code = (int)ARG(0);
    /* Keep the guest return address and register/stack state before the host
     * process terminates.  This distinguishes a deliberate game exit from a
     * loader/entry-point failure and gives us the FC3.dll call site. */
    uint32_t ret = g_esp ? rd32(g_esp) : 0;
    TM_WARN("MSVCR80!exit(%d): caller=%08X function=%08X esp=%08X ebp=%08X eax=%08X ecx=%08X",
            code, ret, g_cur_func, g_esp, g_ebp, g_eax, g_ecx);
    if (g_esp) {
        char words[512]; size_t used = 0;
        for (int i = 0; i < 24; ++i) {
            int n = snprintf(words + used, sizeof words - used, "%s%08X",
                             i ? " " : "", rd32(g_esp + 4u * (uint32_t)i));
            if (n < 0 || (size_t)n >= sizeof words - used) break;
            used += (size_t)n;
        }
        TM_WARN("MSVCR80!exit stack[esp..+0x5c]: %s", words);
    }
    tm_dump_state("guest called MSVCR80!exit");
    g_guest_exit_code = code; g_guest_exit_requested = 1;
    fflush(stdout); fflush(stderr);
    _exit(code);
}
static void shim__exit(void) { shim_exit(); }
static void shim___getmainargs(void) {
    uint32_t pargc = ARG(0), pargv = ARG(1), penv = ARG(2);
    const char *extra = getenv("TM_CMDLINE");
    uint32_t args_va[32];
    int argc = 0;
    args_va[argc++] = tm_gstrdup("C:\\FarCry3\\bin\\farcry3.exe");
    if (extra && *extra) {
        const char *p = extra;
        while (*p && argc < 31) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            const char *start = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            size_t len = (size_t)(p - start);
            char token[256];
            if (len >= sizeof token) len = sizeof token - 1;
            memcpy(token, start, len);
            token[len] = 0;
            args_va[argc++] = tm_gstrdup(token);
        }
    }
    uint32_t argv = tm_galloc((uint32_t)(argc + 1) * 4u);
    uint32_t env  = tm_galloc(4);
    for (int i = 0; i < argc; i++) wr32(argv + (uint32_t)i * 4u, args_va[i]);
    wr32(argv + (uint32_t)argc * 4u, 0);
    wr32(env, 0);
    if (pargc) wr32(pargc, (uint32_t)argc);
    if (pargv) wr32(pargv, argv);
    if (penv)  wr32(penv, env);
    TM_INFO("[localization] CRT argv argc=%d cmdline=%s", argc, extra ? extra : "");
    RETC(0);
}
static void shim__XcptFilter(void) { RETC(0); }
static void shim___CppXcptFilter(void) { RETC(0); }
static void shim__except_handler3(void) { RETC(1); /* ExceptionContinueSearch */ }
static void shim__except_handler4_common(void) { RETC(1); }
static void shim___CxxFrameHandler3(void) { RETC(1); }
static void shim__CxxThrowException(void) {
    uint32_t obj = ARG(0), ti = ARG(1);
    TM_WARN("_CxxThrowException(obj=%08X, ti=%08X) from %08X", obj, ti, g_cur_func);
    tm_eh_raise(obj, ti, g_cur_func);
    RET(0, 2);
}
static void shim___clean_type_info_names_internal(void) { RETC(0); }
static void shim_type_info_dtor(void) { RET(0, 0); } /* __thiscall void(void) */

/* std::exception (12 bytes: [vtable, msg_ptr, dofree]) */
static uint32_t g_std_exc_vtable = 0;
static void shim_exc_ctor_default(void) {
    uint32_t self = g_ecx;
    wr32(self + 0, g_std_exc_vtable);
    wr32(self + 4, 0);
    wr32(self + 8, 0);
    RET(self, 0);
}
static void shim_exc_ctor_str(void) {
    uint32_t self = g_ecx, pstr = ARG(0);
    uint32_t s = pstr ? rd32(pstr) : 0;
    wr32(self + 0, g_std_exc_vtable);
    wr32(self + 4, s ? tm_gstrdup((const char *)G2H(s)) : 0);
    wr32(self + 8, s ? 1 : 0);
    RET(self, 1);
}
static void shim_exc_ctor_copy(void) {
    uint32_t self = g_ecx, other = ARG(0);
    uint32_t s = other ? rd32(other + 4) : 0;
    wr32(self + 0, g_std_exc_vtable);
    wr32(self + 4, s ? tm_gstrdup((const char *)G2H(s)) : 0);
    wr32(self + 8, s ? 1 : 0);
    RET(self, 1);
}
static void shim_exc_dtor(void) {
    uint32_t self = g_ecx;
    if (rd32(self + 8) && rd32(self + 4)) tm_gfree(rd32(self + 4));
    wr32(self + 4, 0); wr32(self + 8, 0);
    RET(0, 0);
}
static void shim_exc_what(void) {
    uint32_t self = g_ecx;
    uint32_t s = rd32(self + 4);
    if (!s) {
        static uint32_t unk = 0;
        if (!unk) unk = tm_gstrdup("Unknown exception");
        s = unk;
    }
    RET(s, 0);
}

static void shim__setjmp3(void) {
    uint32_t jb = ARG(0);
    if (jb) {
        wr32(jb + 0, g_ebp); wr32(jb + 4, g_ebx); wr32(jb + 8, g_edi);
        wr32(jb + 12, g_esi); wr32(jb + 16, g_esp + 4); wr32(jb + 20, rd32(g_esp));
    }
    RETC(0);
}
static void shim_longjmp(void) {
    TM_ERR("MSVCR80!longjmp(jb=%08X, val=%d) from %08X", ARG(0), (int)ARG(1), g_cur_func);
    tm_fatal("longjmp not supported across JIT frames");
}

/* ---------------------------------------------------------------- heap / memory */
static void shim_malloc(void)      { RETC(tm_heap_alloc(tm_heap_process(), 0, ARG(0) ? ARG(0) : 1)); }
static void shim__malloc_crt(void) { shim_malloc(); }
static void shim_calloc(void)      { uint32_t sz = ARG(0) * ARG(1); RETC(tm_heap_alloc(tm_heap_process(), 8, sz ? sz : 1)); }
static void shim_realloc(void) {
    uint32_t p = ARG(0), sz = ARG(1);
    if (!p) { RETC(tm_heap_alloc(tm_heap_process(), 0, sz ? sz : 1)); }
    if (!sz) { tm_heap_free(tm_heap_process(), 0, p); RETC(0); }
    RETC(tm_heap_realloc(tm_heap_process(), 0, p, sz));
}
static void shim_free(void)   { if (ARG(0)) tm_heap_free(tm_heap_process(), 0, ARG(0)); RETC(0); }
static void shim__msize(void) { RETC(ARG(0) ? tm_heap_size(tm_heap_process(), 0, ARG(0)) : 0); }
static void shim__get_heap_handle(void) { RETC(tm_heap_process()); }
static void shim__aligned_malloc(void) {
    uint32_t sz = ARG(0), al = ARG(1);
    if (al < 4) al = 4;
    if (al & (al - 1)) { uint32_t p = 4; while (p < al) p <<= 1; al = p; }
    uint32_t raw = tm_heap_alloc(tm_heap_process(), 0, sz + al + 4);
    if (!raw) RETC(0);
    uint32_t aligned = (raw + 4 + al - 1) & ~(al - 1);
    wr32(aligned - 4, raw);
    RETC(aligned);
}
static void shim__aligned_free(void) {
    uint32_t p = ARG(0);
    if (p) { uint32_t raw = rd32(p - 4); tm_heap_free(tm_heap_process(), 0, raw); }
    RETC(0);
}
static void shim__aligned_msize(void) {
    uint32_t p = ARG(0), al = ARG(1);
    if (!p) RETC(0);
    uint32_t raw = rd32(p - 4);
    uint32_t rsz = tm_heap_size(tm_heap_process(), 0, raw);
    uint32_t delta = p - raw;
    (void)al;
    RETC(rsz > delta ? rsz - delta : 0);
}
static void shim__aligned_realloc(void) {
    uint32_t p = ARG(0), sz = ARG(1), al = ARG(2);
    if (!sz) { if (p) { tm_heap_free(tm_heap_process(), 0, rd32(p - 4)); } RETC(0); }
    if (al < 4) al = 4;
    if (al & (al - 1)) { uint32_t pw = 4; while (pw < al) pw <<= 1; al = pw; }
    uint32_t raw = tm_heap_alloc(tm_heap_process(), 0, sz + al + 4);
    if (!raw) RETC(0);
    uint32_t aligned = (raw + 4 + al - 1) & ~(al - 1);
    wr32(aligned - 4, raw);
    if (p) {
        uint32_t old_raw = rd32(p - 4);
        uint32_t old_rsz = tm_heap_size(tm_heap_process(), 0, old_raw);
        uint32_t old_avail = old_rsz > (p - old_raw) ? old_rsz - (p - old_raw) : 0;
        uint32_t cp = old_avail < sz ? old_avail : sz;
        if (cp) memcpy(G2H(aligned), G2H(p), cp);
        tm_heap_free(tm_heap_process(), 0, old_raw);
    }
    RETC(aligned);
}
static void shim__recalloc(void) {
    uint32_t p = ARG(0), num = ARG(1), sz = ARG(2);
    uint32_t total = num * sz;
    if (!p) { RETC(tm_heap_alloc(tm_heap_process(), 8, total ? total : 1)); }
    if (!total) { tm_heap_free(tm_heap_process(), 0, p); RETC(0); }
    uint32_t old_sz = tm_heap_size(tm_heap_process(), 0, p);
    uint32_t np = tm_heap_realloc(tm_heap_process(), 0, p, total);
    if (np && total > old_sz) memset((uint8_t *)G2H(np) + old_sz, 0, total - old_sz);
    RETC(np);
}
static void shim_memcpy_s(void) {
    uint32_t d = ARG(0), dsz = ARG(1), s = ARG(2), n = ARG(3);
    if (!d || !s || n > dsz) { set_crt_errno(EINVAL); RETC(EINVAL); }
    if (n) memmove(G2H(d), G2H(s), n);
    RETC(0);
}
static void shim_memcpy(void)  { uint32_t d = ARG(0), s = ARG(1), n = ARG(2); if (n) memmove(G2H(d), G2H(s), n); RETC(d); }
static void shim_memmove(void) { uint32_t d = ARG(0), s = ARG(1), n = ARG(2); if (n) memmove(G2H(d), G2H(s), n); RETC(d); }
static void shim_memmove_s(void) {
    uint32_t d = ARG(0), dsz = ARG(1), s = ARG(2), n = ARG(3);
    if (!d || !s || n > dsz) { set_crt_errno(EINVAL); RETC(EINVAL); }
    if (n) memmove(G2H(d), G2H(s), n);
    RETC(0);
}
static void shim_memset(void)  { uint32_t d = ARG(0), c = ARG(1), n = ARG(2); if (n) memset(G2H(d), (int)(c & 0xFF), n); RETC(d); }
static void shim_memcmp(void)  { uint32_t n = ARG(2); RETC(n ? (uint32_t)memcmp(G2H(ARG(0)), G2H(ARG(1)), n) : 0); }
static void shim_memchr(void)  {
    uint32_t p = ARG(0), c = ARG(1), n = ARG(2);
    void *r = n ? memchr(G2H(p), (int)(c & 0xFF), n) : NULL;
    RETC(r ? H2G(r) : 0);
}
static void shim__memicmp(void) {
    const uint8_t *a = G2H(ARG(0)), *b = G2H(ARG(1)); uint32_t n = ARG(2);
    for (uint32_t i = 0; i < n; i++) {
        int ca = tolower(a[i]), cb = tolower(b[i]);
        if (ca != cb) RETC((uint32_t)(ca - cb));
    }
    RETC(0);
}

/* ---------------------------------------------------------------- strings / ctype */
static void shim_strlen(void)  { RETC((uint32_t)strlen(ARGS(0))); }
static void shim_strnlen(void) { RETC((uint32_t)strnlen(ARGS(0), ARG(1))); }
static void shim_strcmp(void)  { RETC((uint32_t)strcmp(ARGS(0), ARGS(1))); }
static void shim_strncmp(void) { RETC((uint32_t)strncmp(ARGS(0), ARGS(1), ARG(2))); }
static void shim_strcoll(void) { RETC((uint32_t)strcmp(ARGS(0), ARGS(1))); }
static void shim__stricmp(void)  { RETC((uint32_t)strcasecmp(ARGS(0), ARGS(1))); }
static void shim__strnicmp(void) { RETC((uint32_t)strncasecmp(ARGS(0), ARGS(1), ARG(2))); }
static void shim_strchr(void)  { const char *r = strchr(ARGS(0), (int)(char)ARG(1)); RETC(r ? H2G(r) : 0); }
static void shim_strrchr(void) { const char *r = strrchr(ARGS(0), (int)(char)ARG(1)); RETC(r ? H2G(r) : 0); }
static void shim_strstr(void)  { const char *r = strstr(ARGS(0), ARGS(1)); RETC(r ? H2G(r) : 0); }
static void shim_strpbrk(void) { const char *r = strpbrk(ARGS(0), ARGS(1)); RETC(r ? H2G(r) : 0); }
static void shim_strcspn(void) { RETC((uint32_t)strcspn(ARGS(0), ARGS(1))); }
static void shim_strncpy(void) { uint32_t d = ARG(0); strncpy((char *)G2H(d), ARGS(1), ARG(2)); RETC(d); }
static void shim_strncat(void) { uint32_t d = ARG(0); strncat((char *)G2H(d), ARGS(1), ARG(2)); RETC(d); }
static void shim_strcpy_s(void) {
    uint32_t d = ARG(0), dsz = ARG(1), s = ARG(2);
    if (!d || !dsz || !s) { set_crt_errno(EINVAL); RETC(EINVAL); }
    const char *src = G2H(s); size_t len = strlen(src);
    if (len + 1 > dsz) { wr8(d, 0); set_crt_errno(ERANGE); RETC(ERANGE); }
    memcpy(G2H(d), src, len + 1);
    RETC(0);
}
static void shim_strcat_s(void) {
    uint32_t d = ARG(0), dsz = ARG(1), s = ARG(2);
    if (!d || !dsz || !s) { set_crt_errno(EINVAL); RETC(EINVAL); }
    char *dst = G2H(d); const char *src = G2H(s);
    size_t dl = strnlen(dst, dsz), sl = strlen(src);
    if (dl + sl + 1 > dsz) { wr8(d, 0); set_crt_errno(ERANGE); RETC(ERANGE); }
    memcpy(dst + dl, src, sl + 1);
    RETC(0);
}
static void shim_strncpy_s(void) {
    uint32_t d = ARG(0), dsz = ARG(1), s = ARG(2), cnt = ARG(3);
    if (!d || !dsz) { set_crt_errno(EINVAL); RETC(EINVAL); }
    if (!s) { wr8(d, 0); RETC(cnt ? EINVAL : 0); }
    const char *src = G2H(s);
    size_t n = (cnt == 0xFFFFFFFFu) ? strlen(src) : strnlen(src, cnt);
    if (n >= dsz) {
        if (cnt == 0xFFFFFFFFu) n = dsz - 1;
        else { wr8(d, 0); set_crt_errno(ERANGE); RETC(ERANGE); }
    }
    memcpy(G2H(d), src, n); wr8(d + (uint32_t)n, 0);
    RETC(0);
}
static void shim__strdup(void) { const char *s = ARGS(0); RETC(s ? tm_gstrdup(s) : 0); }
static void shim__strlwr(void) { uint32_t p = ARG(0); for (char *c = G2H(p); *c; c++) *c = (char)tolower((unsigned char)*c); RETC(p); }
static void shim__strupr(void) { uint32_t p = ARG(0); for (char *c = G2H(p); *c; c++) *c = (char)toupper((unsigned char)*c); RETC(p); }
static __thread uint32_t t_strtok_pos = 0;
static uint32_t do_strtok(uint32_t str, uint32_t delim, uint32_t *ctx) {
    uint32_t p = str ? str : *ctx;
    if (!p) return 0;
    const char *del = G2H(delim);
    char *s = G2H(p);
    s += strspn(s, del);
    if (!*s) { *ctx = 0; return 0; }
    char *tok = s;
    s += strcspn(s, del);
    if (*s) { *s++ = 0; *ctx = H2G(s); } else *ctx = 0;
    return H2G(tok);
}
static void shim_strtok(void) { RETC(do_strtok(ARG(0), ARG(1), &t_strtok_pos)); }
static void shim_strtok_s(void) {
    uint32_t ctx_va = ARG(2);
    uint32_t ctx = ctx_va ? rd32(ctx_va) : 0;
    uint32_t r = do_strtok(ARG(0), ARG(1), &ctx);
    if (ctx_va) wr32(ctx_va, ctx);
    RETC(r);
}
static void shim_strerror(void) {
    static __thread uint32_t t_errbuf = 0;
    if (!t_errbuf) t_errbuf = tm_galloc(256);
    const char *m = strerror((int)ARG(0));
    snprintf((char *)G2H(t_errbuf), 256, "%s", m ? m : "Unknown error");
    RETC(t_errbuf);
}
/* wide strings (UTF-16) */
static void shim_wcslen(void) { RETC((uint32_t)tm_wcslen(ARG(0))); }
static void shim_wcsncpy(void) {
    uint32_t d = ARG(0), s = ARG(1), n = ARG(2);
    uint32_t i = 0;
    for (; i < n; i++) { uint16_t c = rd16(s + 2 * i); wr16(d + 2 * i, c); if (!c) break; }
    for (; i < n; i++) wr16(d + 2 * i, 0);
    RETC(d);
}
static void shim_wcscspn(void) {
    uint32_t s = ARG(0), rej = ARG(1);
    uint32_t i = 0;
    for (;; i++) {
        uint16_t c = rd16(s + 2 * i);
        if (!c) break;
        for (uint32_t j = 0; ; j++) {
            uint16_t r = rd16(rej + 2 * j);
            if (!r) break;
            if (r == c) RETC(i);
        }
    }
    RETC(i);
}
static void shim_wcsstr(void) {
    uint32_t hay = ARG(0), ndl = ARG(1);
    size_t nlen = tm_wcslen(ndl);
    if (!nlen) RETC(hay);
    size_t hlen = tm_wcslen(hay);
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (!memcmp(G2H(hay + (uint32_t)(i * 2)), G2H(ndl), nlen * 2)) RETC(hay + (uint32_t)(i * 2));
    }
    RETC(0);
}
static void shim__wcslwr(void) {
    uint32_t p = ARG(0);
    for (uint32_t i = 0; ; i++) {
        uint16_t c = rd16(p + 2 * i);
        if (!c) break;
        if (c < 128) wr16(p + 2 * i, (uint16_t)tolower(c));
    }
    RETC(p);
}
static void shim__wtoi(void) { char b[64]; tm_w2u(ARG(0), b, sizeof b); RETC((uint32_t)atoi(b)); }
static void shim__itow(void) {
    int32_t val = (int32_t)ARG(0); uint32_t buf = ARG(1); int radix = (int)ARG(2);
    char tmp[64];
    if (radix == 16) snprintf(tmp, sizeof tmp, "%x", (unsigned)val);
    else if (radix == 8) snprintf(tmp, sizeof tmp, "%o", (unsigned)val);
    else snprintf(tmp, sizeof tmp, "%d", val);
    tm_u2w(tmp, buf, 64);
    RETC(buf);
}
static void shim__itoa(void) {
    int32_t val = (int32_t)ARG(0); uint32_t buf = ARG(1); int radix = (int)ARG(2);
    char *out = G2H(buf);
    if (radix == 16) sprintf(out, "%x", (unsigned)val);
    else if (radix == 8) sprintf(out, "%o", (unsigned)val);
    else sprintf(out, "%d", val);
    RETC(buf);
}
static void shim__itoa_s(void) {
    int32_t val = (int32_t)ARG(0); uint32_t buf = ARG(1), sz = ARG(2); int radix = (int)ARG(3);
    char tmp[64];
    if (radix == 16) snprintf(tmp, sizeof tmp, "%x", (unsigned)val);
    else if (radix == 8) snprintf(tmp, sizeof tmp, "%o", (unsigned)val);
    else snprintf(tmp, sizeof tmp, "%d", val);
    if (!buf || strlen(tmp) + 1 > sz) RETC(ERANGE);
    strcpy((char *)G2H(buf), tmp);
    RETC(0);
}
static void shim_atoi(void) { RETC((uint32_t)atoi(ARGS(0))); }
static void shim_atol(void) { RETC((uint32_t)atol(ARGS(0))); }
static void shim__atoi64(void) { RETC64((uint64_t)strtoll(ARGS(0), NULL, 10)); }
static void shim_atof(void) { RETC_ST0(atof(ARGS(0))); }
static void shim_strtol(void) {
    const char *s = ARGS(0); char *e = NULL;
    long r = strtol(s, &e, (int)ARG(2));
    if (ARG(1)) wr32(ARG(1), e ? H2G(e) : 0);
    RETC((uint32_t)r);
}
static void shim_strtoul(void) {
    const char *s = ARGS(0); char *e = NULL;
    unsigned long r = strtoul(s, &e, (int)ARG(2));
    if (ARG(1)) wr32(ARG(1), e ? H2G(e) : 0);
    RETC((uint32_t)r);
}
static void shim__strtoi64(void) {
    const char *s = ARGS(0); char *e = NULL;
    long long r = strtoll(s, &e, (int)ARG(2));
    if (ARG(1)) wr32(ARG(1), e ? H2G(e) : 0);
    RETC64((uint64_t)r);
}
static void shim__strtoui64(void) {
    const char *s = ARGS(0); char *e = NULL;
    unsigned long long r = strtoull(s, &e, (int)ARG(2));
    if (ARG(1)) wr32(ARG(1), e ? H2G(e) : 0);
    RETC64((uint64_t)r);
}
static void shim_strtod(void) {
    const char *s = ARGS(0); char *e = NULL;
    double r = strtod(s, &e);
    if (ARG(1)) wr32(ARG(1), e ? H2G(e) : 0);
    RETC_ST0(r);
}
static void shim_isalnum(void)  { RETC(isalnum((unsigned char)ARG(0))); }
static void shim_isalpha(void)  { RETC(isalpha((unsigned char)ARG(0))); }
static void shim_iscntrl(void)  { RETC(iscntrl((unsigned char)ARG(0))); }
static void shim_isdigit(void)  { RETC(isdigit((unsigned char)ARG(0))); }
static void shim_islower(void)  { RETC(islower((unsigned char)ARG(0))); }
static void shim_ispunct(void)  { RETC(ispunct((unsigned char)ARG(0))); }
static void shim_isspace(void)  { RETC(isspace((unsigned char)ARG(0))); }
static void shim_isupper(void)  { RETC(isupper((unsigned char)ARG(0))); }
static void shim_isxdigit(void) { RETC(isxdigit((unsigned char)ARG(0))); }
static void shim_tolower(void)  { RETC(tolower((unsigned char)ARG(0))); }
static void shim_toupper(void)  { RETC(toupper((unsigned char)ARG(0))); }
static void shim_towlower(void) { uint16_t c = (uint16_t)ARG(0); RETC(c < 128 ? (uint32_t)tolower(c) : (uint32_t)towlower(c)); }
static void shim_towupper(void) { uint16_t c = (uint16_t)ARG(0); RETC(c < 128 ? (uint32_t)toupper(c) : (uint32_t)towupper(c)); }
static void shim__ismbblead(void) { RETC(0); }
static void shim_setlocale(void) {
    static uint32_t c_loc = 0;
    if (!c_loc) c_loc = tm_gstrdup("C");
    RETC(c_loc);
}
static void shim_getenv(void) { RETC(0); }
static void shim_srand(void) { g_crt_rand_seed = ARG(0); RETC(0); }
static void shim_rand(void)  { g_crt_rand_seed = g_crt_rand_seed * 214013u + 2531011u; RETC((g_crt_rand_seed >> 16) & 0x7FFFu); }

/* ---------------------------------------------------------------- math (cdecl, x87 _CI*, __libm_sse2_*) */
static void shim_ceil(void)  { RETC_ST0(ceil(arg_f64(0))); }
static void shim_floor(void) { RETC_ST0(floor(arg_f64(0))); }
static void shim_fabs(void)  { RETC_ST0(fabs(arg_f64(0))); }
static void shim_sin(void)   { RETC_ST0(sin(arg_f64(0))); }
static void shim_cos(void)   { RETC_ST0(cos(arg_f64(0))); }
static void shim_pow(void)   { RETC_ST0(pow(arg_f64(0), arg_f64(2))); }
static void shim_strcpy(void){ uint32_t d = ARG(0); if (d && ARGS(1)) strcpy((char *)G2H(d), ARGS(1)); RETC(d); }
static void shim_signal(void){ RETC(0); }
static void shim_system(void){ RETC((uint32_t)-1); }
static void shim_frexp(void) { int e = 0; double r = frexp(arg_f64(0), &e); if (ARG(2)) wr32(ARG(2), (uint32_t)e); RETC_ST0(r); }
static void shim_ldexp(void) { RETC_ST0(ldexp(arg_f64(0), (int)ARG(2))); }
static void shim_modf(void)  { double ip = 0; double r = modf(arg_f64(0), &ip); if (ARG(2)) memcpy(G2H(ARG(2)), &ip, 8); RETC_ST0(r); }
static void shim__finite(void) { RETC(isfinite(arg_f64(0)) ? 1 : 0); }
static void shim__isnan(void)  { RETC(isnan(arg_f64(0)) ? 1 : 0); }
static void shim__clearfp(void) { RETC(0); }
static void shim__controlfp_s(void) { if (ARG(0)) wr32(ARG(0), 0); RETC(0); }
static void shim__controlfp(void) { RETC(0); }
static void shim_ldiv(void) {
    int32_t num = (int32_t)ARG(0), den = (int32_t)ARG(1);
    int32_t q = den ? num / den : 0, r = den ? num % den : 0;
    g_eax = (uint32_t)q; g_edx = (uint32_t)r; g_esp += 4u;
}
/* x87 _CI* intrinsics: take ST(0) [and ST(1) for pow/fmod/atan2], result in ST(0), pop ret only */
#define CI_UNARY(name, fn) static void shim__CI##name(void) { g_st[0] = fn(g_st[0]); g_esp += 4u; }
CI_UNARY(acos, acos)
CI_UNARY(asin, asin)
CI_UNARY(atan, atan)
CI_UNARY(cos,  cos)
CI_UNARY(cosh, cosh)
CI_UNARY(exp,  exp)
CI_UNARY(log,  log)
CI_UNARY(log10, log10)
CI_UNARY(sin,  sin)
CI_UNARY(sinh, sinh)
CI_UNARY(sqrt, sqrt)
CI_UNARY(tan,  tan)
CI_UNARY(tanh, tanh)
static void shim__CIpow(void)   { double y = fp_pop_impl(g_st, &g_fp_top); g_st[0] = pow(g_st[0], y); g_esp += 4u; }
static void shim__CIfmod(void)  { double y = fp_pop_impl(g_st, &g_fp_top); g_st[0] = fmod(g_st[0], y); g_esp += 4u; }
static void shim__CIatan2(void) { double x = fp_pop_impl(g_st, &g_fp_top); g_st[0] = atan2(g_st[0], x); g_esp += 4u; }
/* __libm_sse2_* intrinsics: double in xmm0 [and xmm1], result in xmm0, pop ret only */
#define SSE2_UNARY(name, fn) static void shim___libm_sse2_##name(void) { g_xmm[0].f64[0] = fn(g_xmm[0].f64[0]); g_esp += 4u; }
SSE2_UNARY(acos,  acos)
SSE2_UNARY(asin,  asin)
SSE2_UNARY(atan,  atan)
SSE2_UNARY(cos,   cos)
SSE2_UNARY(exp,   exp)
SSE2_UNARY(log,   log)
SSE2_UNARY(log10, log10)
SSE2_UNARY(sin,   sin)
SSE2_UNARY(tan,   tan)
static void shim___libm_sse2_atan2(void) { g_xmm[0].f64[0] = atan2(g_xmm[0].f64[0], g_xmm[1].f64[0]); g_esp += 4u; }
static void shim___libm_sse2_pow(void)   { g_xmm[0].f64[0] = pow(g_xmm[0].f64[0], g_xmm[1].f64[0]); g_esp += 4u; }
/* __libm_sse2_*f intrinsics: float in xmm0 [and xmm1], result in xmm0, pop ret only */
#define SSE2_UNARYF(name, fn) static void shim___libm_sse2_##name(void) { g_xmm[0].f32[0] = fn(g_xmm[0].f32[0]); g_esp += 4u; }
SSE2_UNARYF(acosf,  acosf)
SSE2_UNARYF(asinf,  asinf)
SSE2_UNARYF(atanf,  atanf)
SSE2_UNARYF(cosf,   cosf)
SSE2_UNARYF(expf,   expf)
SSE2_UNARYF(log10f, log10f)
SSE2_UNARYF(logf,   logf)
SSE2_UNARYF(sinf,   sinf)
SSE2_UNARYF(tanf,   tanf)
static void shim___libm_sse2_powf(void)  { g_xmm[0].f32[0] = powf(g_xmm[0].f32[0], g_xmm[1].f32[0]); g_esp += 4u; }

/* ---------------------------------------------------------------- qsort (guest comparator) */
static void guest_swap(uint8_t *a, uint8_t *b, uint32_t sz) {
    uint8_t tmp[64];
    while (sz > 0) {
        uint32_t n = sz > sizeof tmp ? (uint32_t)sizeof tmp : sz;
        memcpy(tmp, a, n); memcpy(a, b, n); memcpy(b, tmp, n);
        a += n; b += n; sz -= n;
    }
}
static void guest_sift(uint32_t base, uint32_t start, uint32_t end, uint32_t sz, uint32_t cmp) {
    uint32_t root = start;
    while (root * 2 + 1 <= end) {
        uint32_t child = root * 2 + 1, swap_idx = root;
        if ((int32_t)tm_call_guest(cmp, 2, base + swap_idx * sz, base + child * sz) < 0) swap_idx = child;
        if (child + 1 <= end && (int32_t)tm_call_guest(cmp, 2, base + swap_idx * sz, base + (child + 1) * sz) < 0) swap_idx = child + 1;
        if (swap_idx == root) return;
        guest_swap(G2H(base + root * sz), G2H(base + swap_idx * sz), sz);
        root = swap_idx;
    }
}
static void shim_qsort(void) {
    uint32_t base = ARG(0), num = ARG(1), sz = ARG(2), cmp = ARG(3);
    if (num > 1 && sz > 0 && cmp) {
        for (int64_t s = (int64_t)(num - 2) / 2; s >= 0; s--)
            guest_sift(base, (uint32_t)s, num - 1, sz, cmp);
        for (uint32_t e = num - 1; e > 0; e--) {
            guest_swap(G2H(base), G2H(base + e * sz), sz);
            guest_sift(base, 0, e - 1, sz, cmp);
        }
    }
    RETC(0);
}

/* ---------------------------------------------------------------- guest printf / scanf */
static int guest_vsnprintf(char *out, size_t cap, const char *fmt, uint32_t va) {
    size_t pos = 0;
    #define EMIT(ch) do { char _c = (ch); if (out && pos + 1 < cap) out[pos] = _c; pos++; } while (0)
    #define EMIT_S(s, l) do { for (size_t _i = 0; _i < (l); _i++) EMIT((s)[_i]); } while (0)
    while (*fmt) {
        if (*fmt != '%') { EMIT(*fmt++); continue; }
        fmt++;
        if (*fmt == '%') { EMIT('%'); fmt++; continue; }
        char spec[64]; size_t sp = 0; spec[sp++] = '%';
        /* flags */
        while (*fmt && strchr("-+ #0", *fmt) && sp < 40) spec[sp++] = *fmt++;
        /* width */
        if (*fmt == '*') {
            int w = (int)rd32(va); va += 4;
            sp += (size_t)snprintf(spec + sp, sizeof spec - sp, "%d", w);
            fmt++;
        } else {
            while (isdigit((unsigned char)*fmt) && sp < 48) spec[sp++] = *fmt++;
        }
        /* precision */
        if (*fmt == '.') {
            spec[sp++] = *fmt++;
            if (*fmt == '*') {
                int p = (int)rd32(va); va += 4;
                sp += (size_t)snprintf(spec + sp, sizeof spec - sp, "%d", p);
                fmt++;
            } else {
                while (isdigit((unsigned char)*fmt) && sp < 54) spec[sp++] = *fmt++;
            }
        }
        /* length modifier */
        int is64 = 0, is_wide = 0;
        if (fmt[0] == 'I' && fmt[1] == '6' && fmt[2] == '4') { is64 = 1; fmt += 3; }
        else if (fmt[0] == 'I' && fmt[1] == '3' && fmt[2] == '2') { fmt += 3; }
        else if (fmt[0] == 'l' && fmt[1] == 'l') { is64 = 1; fmt += 2; }
        else if (fmt[0] == 'l') { is_wide = 1; fmt++; }
        else if (fmt[0] == 'h') { fmt++; if (*fmt == 'h') fmt++; }
        else if (fmt[0] == 'z' || fmt[0] == 'I') { fmt++; }

        char conv = *fmt ? *fmt++ : 0;
        if (!conv) break;
        char tmp[512];
        if (conv == 's' || conv == 'S') {
            uint32_t ptr = rd32(va); va += 4;
            int wide = (conv == 'S') || is_wide;
            char wbuf[2048];
            const char *s = "(null)";
            if (ptr) {
                if (wide) s = tm_w2u(ptr, wbuf, sizeof wbuf);
                else s = (const char *)G2H(ptr);
            }
            spec[sp++] = 's'; spec[sp] = 0;
            int n = snprintf(NULL, 0, spec, s);
            if (n > 0) {
                char *big = n < (int)sizeof tmp ? tmp : malloc((size_t)n + 1);
                snprintf(big, (size_t)n + 1, spec, s);
                EMIT_S(big, (size_t)n);
                if (big != tmp) free(big);
            }
        } else if (conv == 'c' || conv == 'C') {
            int ch = (int)rd32(va); va += 4;
            spec[sp++] = 'c'; spec[sp] = 0;
            int n = snprintf(tmp, sizeof tmp, spec, ch & 0xFF);
            if (n > 0) EMIT_S(tmp, (size_t)n);
        } else if (conv == 'd' || conv == 'i') {
            if (is64) {
                int64_t v = (int64_t)((uint64_t)rd32(va) | ((uint64_t)rd32(va + 4) << 32)); va += 8;
                spec[sp++] = 'l'; spec[sp++] = 'l'; spec[sp++] = conv; spec[sp] = 0;
                int n = snprintf(tmp, sizeof tmp, spec, (long long)v);
                if (n > 0) EMIT_S(tmp, (size_t)n);
            } else {
                int32_t v = (int32_t)rd32(va); va += 4;
                spec[sp++] = conv; spec[sp] = 0;
                int n = snprintf(tmp, sizeof tmp, spec, v);
                if (n > 0) EMIT_S(tmp, (size_t)n);
            }
        } else if (conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            if (is64) {
                uint64_t v = (uint64_t)rd32(va) | ((uint64_t)rd32(va + 4) << 32); va += 8;
                spec[sp++] = 'l'; spec[sp++] = 'l'; spec[sp++] = conv; spec[sp] = 0;
                int n = snprintf(tmp, sizeof tmp, spec, (unsigned long long)v);
                if (n > 0) EMIT_S(tmp, (size_t)n);
            } else {
                uint32_t v = rd32(va); va += 4;
                spec[sp++] = conv; spec[sp] = 0;
                int n = snprintf(tmp, sizeof tmp, spec, v);
                if (n > 0) EMIT_S(tmp, (size_t)n);
            }
        } else if (conv == 'p') {
            uint32_t v = rd32(va); va += 4;
            int n = snprintf(tmp, sizeof tmp, "%08X", v);
            if (n > 0) EMIT_S(tmp, (size_t)n);
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A') {
            uint64_t u = (uint64_t)rd32(va) | ((uint64_t)rd32(va + 4) << 32); va += 8;
            double d; memcpy(&d, &u, 8);
            spec[sp++] = conv; spec[sp] = 0;
            int n = snprintf(tmp, sizeof tmp, spec, d);
            if (n > 0) EMIT_S(tmp, (size_t)n);
        } else if (conv == 'n') {
            uint32_t ptr = rd32(va); va += 4;
            if (ptr) wr32(ptr, (uint32_t)pos);
        } else {
            EMIT('%'); EMIT(conv);
        }
    }
    if (out && cap > 0) out[pos < cap ? pos : cap - 1] = 0;
    #undef EMIT
    #undef EMIT_S
    return (int)pos;
}

static int guest_vsnwprintf(uint32_t wout, size_t cap, uint32_t wfmt, uint32_t va) {
    char fmt[2048]; tm_w2u(wfmt, fmt, sizeof fmt);
    /* In wide printf, %s is wide (UTF-16) and %S is narrow (ANSI). Swap s/S when not prefixed with l/h. */
    char adj[2048]; size_t ai = 0;
    for (size_t i = 0; fmt[i] && ai + 4 < sizeof adj; ) {
        if (fmt[i] != '%') { adj[ai++] = fmt[i++]; continue; }
        adj[ai++] = fmt[i++];
        if (fmt[i] == '%') { adj[ai++] = fmt[i++]; continue; }
        while (fmt[i] && strchr("-+ #0.*0123456789", fmt[i]) && ai + 4 < sizeof adj) adj[ai++] = fmt[i++];
        if (fmt[i] == 's') { adj[ai++] = 'S'; i++; }
        else if (fmt[i] == 'S') { adj[ai++] = 's'; i++; }
        else if (fmt[i] == 'h' && fmt[i + 1] == 's') { adj[ai++] = 's'; i += 2; }
        else if (fmt[i] == 'l' && fmt[i + 1] == 's') { adj[ai++] = 'S'; i += 2; }
        else if (fmt[i]) adj[ai++] = fmt[i++];
    }
    adj[ai] = 0;
    char tmp[4096];
    int n = guest_vsnprintf(tmp, sizeof tmp, adj, va);
    if (wout && cap > 0) {
        uint16_t u16[4096];
        int wl = tm_utf8_to_utf16(tmp, u16, 4095);
        int c = (size_t)wl < cap ? wl : (int)cap - 1;
        memcpy(G2H(wout), u16, (size_t)c * 2);
        wr16(wout + (uint32_t)c * 2, 0);
        return wl;
    }
    return n;
}

static int guest_vsscanf(const char *str, const char *fmt, uint32_t va, int is_s) {
    const char *s = str, *f = fmt;
    int matched = 0;
    while (*f) {
        if (isspace((unsigned char)*f)) {
            while (isspace((unsigned char)*f)) f++;
            while (isspace((unsigned char)*s)) s++;
            continue;
        }
        if (*f != '%') {
            if (*s != *f) break;
            s++; f++; continue;
        }
        f++;
        if (*f == '%') { if (*s != '%') break; s++; f++; continue; }
        int suppress = 0;
        if (*f == '*') { suppress = 1; f++; }
        int width = 0;
        while (isdigit((unsigned char)*f)) width = width * 10 + (*f++ - '0');
        int is64 = 0, is_short = 0, is_long = 0;
        if (f[0] == 'I' && f[1] == '6' && f[2] == '4') { is64 = 1; f += 3; }
        else if (f[0] == 'l' && f[1] == 'l') { is64 = 1; f += 2; }
        else if (f[0] == 'l') { is_long = 1; f++; }
        else if (f[0] == 'h') { is_short = 1; f++; }
        char conv = *f ? *f++ : 0;
        if (!conv) break;

        if (conv == 'n') {
            if (!suppress) { uint32_t dst = rd32(va); va += 4; if (dst) wr32(dst, (uint32_t)(s - str)); }
            continue;
        }
        if (conv == 'c') {
            int n = width ? width : 1;
            uint32_t dst = 0, dsz = 0xFFFFFFFFu;
            if (!suppress) { dst = rd32(va); va += 4; if (is_s) { dsz = rd32(va); va += 4; } }
            int i = 0;
            for (; i < n && *s; i++, s++) if (!suppress && (uint32_t)i < dsz) wr8(dst + (uint32_t)i, (uint8_t)*s);
            if (i < n) break;
            if (!suppress) matched++;
            continue;
        }
        while (isspace((unsigned char)*s)) s++;
        if (!*s) break;
        if (conv == 's') {
            uint32_t dst = 0, dsz = 0xFFFFFFFFu;
            if (!suppress) { dst = rd32(va); va += 4; if (is_s) { dsz = rd32(va); va += 4; } }
            int maxc = width ? width : 1000000;
            int i = 0;
            while (*s && !isspace((unsigned char)*s) && i < maxc) {
                if (!suppress && (uint32_t)i + 1 < dsz) wr8(dst + (uint32_t)i, (uint8_t)*s);
                s++; i++;
            }
            if (!i) break;
            if (!suppress && dst && dsz) wr8(dst + (uint32_t)((uint32_t)i < dsz ? i : (int)dsz - 1), 0);
            if (!suppress) matched++;
        } else if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
            int base = (conv == 'x' || conv == 'X') ? 16 : (conv == 'o' ? 8 : (conv == 'i' ? 0 : 10));
            char buf[128]; int n = 0;
            int maxc = (width && width < 127) ? width : 127;
            const char *p = s;
            while (n < maxc && p[n]) { buf[n] = p[n]; n++; }
            buf[n] = 0;
            char *end = NULL;
            uint64_t val = (conv == 'd' || conv == 'i') ? (uint64_t)strtoll(buf, &end, base) : strtoull(buf, &end, base);
            if (end == buf) break;
            s += (end - buf);
            if (!suppress) {
                uint32_t dst = rd32(va); va += 4;
                if (dst) {
                    if (is64) memcpy(G2H(dst), &val, 8);
                    else if (is_short) wr16(dst, (uint16_t)val);
                    else wr32(dst, (uint32_t)val);
                }
                matched++;
            }
        } else if (conv == 'f' || conv == 'F' || conv == 'e' || conv == 'E' || conv == 'g' || conv == 'G') {
            char buf[128]; int n = 0;
            int maxc = (width && width < 127) ? width : 127;
            while (n < maxc && s[n]) { buf[n] = s[n]; n++; }
            buf[n] = 0;
            char *end = NULL;
            double d = strtod(buf, &end);
            if (end == buf) break;
            s += (end - buf);
            if (!suppress) {
                uint32_t dst = rd32(va); va += 4;
                if (dst) {
                    if (is_long) memcpy(G2H(dst), &d, 8);
                    else { float fv = (float)d; memcpy(G2H(dst), &fv, 4); }
                }
                matched++;
            }
        } else break;
    }
    return matched;
}

static void shim_sprintf(void)    { RETC((uint32_t)guest_vsnprintf(G2H(ARG(0)), 0x100000, ARGS(1), g_esp + 12)); }
static void shim_sprintf_s(void)  { RETC((uint32_t)guest_vsnprintf(G2H(ARG(0)), ARG(1), ARGS(2), g_esp + 16)); }
static void shim_vsprintf(void)   { RETC((uint32_t)guest_vsnprintf(G2H(ARG(0)), 0x100000, ARGS(1), ARG(2))); }
static void shim_vsprintf_s(void) { RETC((uint32_t)guest_vsnprintf(G2H(ARG(0)), ARG(1), ARGS(2), ARG(3))); }
static void shim__snprintf(void) {
    int n = guest_vsnprintf(ARG(0) ? G2H(ARG(0)) : NULL, ARG(1), ARGS(2), g_esp + 16);
    RETC((uint32_t)(ARG(1) && (uint32_t)n >= ARG(1) ? -1 : n));
}
static void shim__snprintf_s(void) {
    uint32_t dst = ARG(0), dsz = ARG(1), cnt = ARG(2);
    size_t cap = (cnt == 0xFFFFFFFFu || cnt + 1 > dsz) ? dsz : cnt + 1;
    RETC((uint32_t)guest_vsnprintf(dst ? G2H(dst) : NULL, cap, ARGS(3), g_esp + 20));
}
static void shim__vsnprintf(void) {
    int n = guest_vsnprintf(ARG(0) ? G2H(ARG(0)) : NULL, ARG(1), ARGS(2), ARG(3));
    RETC((uint32_t)(ARG(1) && (uint32_t)n >= ARG(1) ? -1 : n));
}
static void shim__vsnprintf_s(void) {
    uint32_t dst = ARG(0), dsz = ARG(1), cnt = ARG(2);
    size_t cap = (cnt == 0xFFFFFFFFu || cnt + 1 > dsz) ? dsz : cnt + 1;
    RETC((uint32_t)guest_vsnprintf(dst ? G2H(dst) : NULL, cap, ARGS(3), ARG(4)));
}
static void shim__vscprintf(void) { RETC((uint32_t)guest_vsnprintf(NULL, 0, ARGS(0), ARG(1))); }
static void shim__vsnwprintf(void) { RETC((uint32_t)guest_vsnwprintf(ARG(0), ARG(1), ARG(2), ARG(3))); }
static void shim__vswprintf(void)  { RETC((uint32_t)guest_vsnwprintf(ARG(0), 0x10000, ARG(1), ARG(2))); }
static void shim__vswprintf_c_l(void) { RETC((uint32_t)guest_vsnwprintf(ARG(0), ARG(1), ARG(2), ARG(4))); }
static void shim_sscanf(void)   { RETC((uint32_t)guest_vsscanf(ARGS(0), ARGS(1), g_esp + 12, 0)); }
static void shim_sscanf_s(void) { RETC((uint32_t)guest_vsscanf(ARGS(0), ARGS(1), g_esp + 12, 1)); }

/* ---------------------------------------------------------------- stdio / low-level I/O */
#define MAX_CRT_FILES 256
#define CRT_FILE_STRIDE 32u
static uint32_t g_iob_base = 0;
static FILE *g_crt_files[MAX_CRT_FILES];
static pthread_mutex_t g_io_mu = PTHREAD_MUTEX_INITIALIZER;

static void ensure_iob(void) {
    if (g_iob_base) return;
    g_iob_base = tm_galloc(MAX_CRT_FILES * CRT_FILE_STRIDE);
    g_crt_files[0] = stdin;
    g_crt_files[1] = stdout;
    g_crt_files[2] = stderr;
}
static FILE *fp_from_guest(uint32_t va) {
    if (!g_iob_base || va < g_iob_base) return NULL;
    uint32_t idx = (va - g_iob_base) / CRT_FILE_STRIDE;
    return idx < MAX_CRT_FILES ? g_crt_files[idx] : NULL;
}
static uint32_t fp_alloc(FILE *f) {
    if (!f) return 0;
    pthread_mutex_lock(&g_io_mu);
    ensure_iob();
    for (int i = 3; i < MAX_CRT_FILES; i++) {
        if (!g_crt_files[i]) { g_crt_files[i] = f; pthread_mutex_unlock(&g_io_mu); return g_iob_base + (uint32_t)i * CRT_FILE_STRIDE; }
    }
    pthread_mutex_unlock(&g_io_mu);
    fclose(f);
    return 0;
}
static void shim___iob_func(void) {
    pthread_mutex_lock(&g_io_mu); ensure_iob(); pthread_mutex_unlock(&g_io_mu);
    RETC(g_iob_base);
}
static void shim_printf(void) {
    char tmp[2048]; int n = guest_vsnprintf(tmp, sizeof tmp, ARGS(0), g_esp + 8);
    TM_INFO("[CRT] %s", tmp);
    RETC((uint32_t)n);
}
static void shim_fprintf(void) {
    FILE *f = fp_from_guest(ARG(0));
    char tmp[2048]; int n = guest_vsnprintf(tmp, sizeof tmp, ARGS(1), g_esp + 12);
    if (f && f != stdout && f != stderr) fwrite(tmp, 1, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1), f);
    else TM_INFO("[CRT] %s", tmp);
    RETC((uint32_t)n);
}
static void shim_vfprintf(void) {
    FILE *f = fp_from_guest(ARG(0));
    char tmp[2048]; int n = guest_vsnprintf(tmp, sizeof tmp, ARGS(1), ARG(2));
    if (f && f != stdout && f != stderr) fwrite(tmp, 1, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1), f);
    else TM_INFO("[CRT] %s", tmp);
    RETC((uint32_t)n);
}
static void ensure_parent_dirs(const char *host) {
    char tmp[2048]; snprintf(tmp, sizeof tmp, "%s", host);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
}
static FILE *crt_fopen_impl(const char *wpath, const char *mode) {
    char host[2048];
    tm_path_to_host(wpath, host, sizeof host);
    /* strip Windows-only mode flags like 't', 'S', 'R', 'c', 'n' */
    char m[16]; int mi = 0;
    int creating = 0;
    for (const char *p = mode; p && *p && mi < 12; p++) {
        if (*p == 'w' || *p == 'a' || *p == '+') creating = 1;
        if (*p == 'r' || *p == 'w' || *p == 'a' || *p == '+' || *p == 'b') m[mi++] = *p;
    }
    m[mi] = 0;
    if (!m[0]) strcpy(m, "rb");
    if (creating) ensure_parent_dirs(host);
    FILE *f = fopen(host, m);
    if (!f) set_crt_errno(errno);
    return f;
}
static void shim_fopen(void)   { RETC(fp_alloc(crt_fopen_impl(ARGS(0), ARGS(1)))); }
static void shim__fsopen(void) { RETC(fp_alloc(crt_fopen_impl(ARGS(0), ARGS(1)))); }
/* fopen_s(FILE **out, const char *path, const char *mode), MSVC cdecl. */
static void shim_fopen_s(void) {
    uint32_t out = ARG(0);
    if (!out) RETC(EINVAL);
    FILE *f = crt_fopen_impl(ARGS(1), ARGS(2));
    if (!f) { wr32(out, 0); RETC((uint32_t)(errno ? errno : ENOENT)); }
    wr32(out, fp_alloc(f));
    RETC(0);
}
static void shim_fclose(void) {
    uint32_t va = ARG(0);
    pthread_mutex_lock(&g_io_mu);
    if (g_iob_base && va >= g_iob_base) {
        uint32_t idx = (va - g_iob_base) / CRT_FILE_STRIDE;
        if (idx >= 3 && idx < MAX_CRT_FILES && g_crt_files[idx]) {
            fclose(g_crt_files[idx]); g_crt_files[idx] = NULL;
        }
    }
    pthread_mutex_unlock(&g_io_mu);
    RETC(0);
}
static void shim_fflush(void) { FILE *f = fp_from_guest(ARG(0)); if (f) fflush(f); RETC(0); }
static void shim_fread(void) {
    FILE *f = fp_from_guest(ARG(3));
    if (!f) RETC(0);
    RETC((uint32_t)fread(G2H(ARG(0)), ARG(1), ARG(2), f));
}
static void shim_fwrite(void) {
    FILE *f = fp_from_guest(ARG(3));
    if (!f) RETC(0);
    RETC((uint32_t)fwrite(G2H(ARG(0)), ARG(1), ARG(2), f));
}
static void shim_fseek(void) {
    FILE *f = fp_from_guest(ARG(0));
    if (!f) RETC((uint32_t)-1);
    RETC((uint32_t)fseek(f, (long)(int32_t)ARG(1), (int)ARG(2)));
}
static void shim_ftell(void) { FILE *f = fp_from_guest(ARG(0)); RETC(f ? (uint32_t)ftell(f) : (uint32_t)-1); }
static void shim_fgets(void) {
    FILE *f = fp_from_guest(ARG(2));
    if (!f) RETC(0);
    char *r = fgets((char *)G2H(ARG(0)), (int)ARG(1), f);
    RETC(r ? ARG(0) : 0);
}
static void shim_fputc(void) { FILE *f = fp_from_guest(ARG(1)); RETC(f ? (uint32_t)fputc((int)ARG(0), f) : (uint32_t)EOF); }
static void shim_fputs(void) { FILE *f = fp_from_guest(ARG(1)); RETC(f ? (uint32_t)fputs(ARGS(0), f) : (uint32_t)EOF); }

/* low-level fd table */
#define MAX_CRT_FDS 256
static int g_crt_fds[MAX_CRT_FDS];
static int fd_alloc(int hfd) {
    if (hfd < 0) return -1;
    pthread_mutex_lock(&g_io_mu);
    for (int i = 3; i < MAX_CRT_FDS; i++) {
        if (g_crt_fds[i] == 0) { g_crt_fds[i] = hfd + 1; pthread_mutex_unlock(&g_io_mu); return i; }
    }
    pthread_mutex_unlock(&g_io_mu);
    close(hfd);
    return -1;
}
static int fd_get(int gfd) {
    if (gfd >= 0 && gfd < 3) return gfd;
    if (gfd >= 3 && gfd < MAX_CRT_FDS && g_crt_fds[gfd] > 0) return g_crt_fds[gfd] - 1;
    return -1;
}
static void shim__open(void) {
    char host[2048]; tm_path_to_host(ARGS(0), host, sizeof host);
    int wflags = (int)ARG(1);
    int pflags = 0;
    if ((wflags & 3) == 1) pflags |= O_WRONLY;
    else if ((wflags & 3) == 2) pflags |= O_RDWR;
    else pflags |= O_RDONLY;
    if (wflags & 0x0100) { pflags |= O_CREAT; ensure_parent_dirs(host); }
    if (wflags & 0x0200) pflags |= O_TRUNC;
    if (wflags & 0x0008) pflags |= O_APPEND;
    int fd = open(host, pflags, 0644);
    if (fd < 0) { set_crt_errno(errno); RETC((uint32_t)-1); }
    RETC((uint32_t)fd_alloc(fd));
}
static void shim__close(void) {
    int gfd = (int)ARG(0);
    int hfd = fd_get(gfd);
    if (hfd < 0) RETC((uint32_t)-1);
    if (gfd >= 3) { close(hfd); g_crt_fds[gfd] = 0; }
    RETC(0);
}
static void shim__read(void) {
    int hfd = fd_get((int)ARG(0));
    if (hfd < 0) RETC((uint32_t)-1);
    RETC((uint32_t)read(hfd, G2H(ARG(1)), ARG(2)));
}
static void shim__lseeki64(void) {
    int hfd = fd_get((int)ARG(0));
    if (hfd < 0) RETC64((uint64_t)-1);
    int64_t off = (int64_t)arg_u64(1);
    off_t r = lseek(hfd, (off_t)off, (int)ARG(3));
    RETC64((uint64_t)(int64_t)r);
}
static void shim__fdopen(void) {
    int hfd = fd_get((int)ARG(0));
    if (hfd < 0) RETC(0);
    int dupfd = dup(hfd);
    FILE *f = fdopen(dupfd, "r+b");
    if (!f) f = fdopen(dupfd, "rb");
    if (!f) { close(dupfd); RETC(0); }
    RETC(fp_alloc(f));
}
static void write_stat64(uint32_t dst, const struct stat *st) {
    memset(G2H(dst), 0, 56);
    uint16_t mode = 0;
    if (S_ISDIR(st->st_mode)) mode |= 0x4000;
    else mode |= 0x8000;
    if (st->st_mode & 0444) mode |= 0x0100;
    if (st->st_mode & 0222) mode |= 0x0080;
    wr16(dst + 6, mode);
    wr16(dst + 8, (uint16_t)st->st_nlink);
    int64_t sz = (int64_t)st->st_size, at = (int64_t)st->st_atime, mt = (int64_t)st->st_mtime, ct = (int64_t)st->st_ctime;
    memcpy(G2H(dst + 24), &sz, 8);
    memcpy(G2H(dst + 32), &at, 8);
    memcpy(G2H(dst + 40), &mt, 8);
    memcpy(G2H(dst + 48), &ct, 8);
}
static void shim__stat64(void) {
    char host[2048]; tm_path_to_host(ARGS(0), host, sizeof host);
    struct stat st;
    if (stat(host, &st) != 0) { set_crt_errno(errno); RETC((uint32_t)-1); }
    write_stat64(ARG(1), &st);
    RETC(0);
}
static void shim__fstat64(void) {
    int hfd = fd_get((int)ARG(0));
    struct stat st;
    if (hfd < 0 || fstat(hfd, &st) != 0) { set_crt_errno(errno); RETC((uint32_t)-1); }
    write_stat64(ARG(1), &st);
    RETC(0);
}
static void shim__chmod(void) { RETC(0); }
static void shim__mkdir(void) {
    char host[2048]; tm_path_to_host(ARGS(0), host, sizeof host);
    ensure_parent_dirs(host);
    RETC(mkdir(host, 0755) == 0 ? 0 : (uint32_t)-1);
}
static void shim__getcwd(void) {
    uint32_t buf = ARG(0), sz = ARG(1);
    const char *cwd = "C:\\FarCry3\\bin";
    if (!buf) RETC(tm_gstrdup(cwd));
    snprintf((char *)G2H(buf), sz, "%s", cwd);
    RETC(buf);
}
static void shim__stat64i32(void) {
    char host[2048]; tm_path_to_host(ARGS(0), host, sizeof host);
    struct stat st;
    if (stat(host, &st) != 0) { set_crt_errno(errno); RETC((uint32_t)-1); }
    /* struct _stat64i32 (48 bytes): dev(0) ino(4) mode(6) nlink(8) uid(10) gid(12) rdev(16) size(20) atime(24) mtime(32) ctime(40) */
    uint32_t dst = ARG(1);
    memset(G2H(dst), 0, 48);
    uint16_t mode = S_ISDIR(st.st_mode) ? 0x4000 : 0x8000;
    if (st.st_mode & 0444) mode |= 0x0100;
    if (st.st_mode & 0222) mode |= 0x0080;
    wr16(dst + 6, mode);
    wr16(dst + 8, (uint16_t)st.st_nlink);
    wr32(dst + 20, (uint32_t)st.st_size);
    int64_t at = (int64_t)st.st_atime, mt = (int64_t)st.st_mtime, ct = (int64_t)st.st_ctime;
    memcpy(G2H(dst + 24), &at, 8);
    memcpy(G2H(dst + 32), &mt, 8);
    memcpy(G2H(dst + 40), &ct, 8);
    RETC(0);
}
static void shim__fileno(void) {
    FILE *f = fp_from_guest(ARG(0));
    RETC(f ? (uint32_t)fileno(f) : (uint32_t)-1);
}
static void shim__setmode(void) { RETC(0x8000u); }
static void shim__getch(void) { RETC(0); }
static void shim__popen(void) { RETC(0); }
static void shim__pclose(void) { RETC((uint32_t)-1); }
static void shim_perror(void) { TM_WARN("CRT!perror(%s)", ARGS(0) ? ARGS(0) : ""); RETC(0); }
static void shim_clearerr(void) { FILE *f = fp_from_guest(ARG(0)); if (f) clearerr(f); RETC(0); }
static void shim_feof(void) { FILE *f = fp_from_guest(ARG(0)); RETC(f ? (uint32_t)feof(f) : 1u); }
static void shim_ferror(void) { FILE *f = fp_from_guest(ARG(0)); RETC(f ? (uint32_t)ferror(f) : 1u); }
static void shim_getc(void) { FILE *f = fp_from_guest(ARG(0)); RETC(f ? (uint32_t)fgetc(f) : (uint32_t)EOF); }
static void shim_ungetc(void) { FILE *f = fp_from_guest(ARG(1)); RETC(f ? (uint32_t)ungetc((int)ARG(0), f) : (uint32_t)EOF); }
static void shim_setvbuf(void) { RETC(0); }
static void shim_freopen(void) {
    FILE *nf = crt_fopen_impl(ARGS(0), ARGS(1));
    if (!nf) RETC(0);
    uint32_t va = ARG(2);
    pthread_mutex_lock(&g_io_mu);
    if (g_iob_base && va >= g_iob_base) {
        uint32_t idx = (va - g_iob_base) / CRT_FILE_STRIDE;
        if (idx < MAX_CRT_FILES) {
            if (idx >= 3 && g_crt_files[idx]) fclose(g_crt_files[idx]);
            g_crt_files[idx] = nf;
            pthread_mutex_unlock(&g_io_mu);
            RETC(va);
        }
    }
    pthread_mutex_unlock(&g_io_mu);
    RETC(fp_alloc(nf));
}
static void shim_fscanf(void) {
    FILE *f = fp_from_guest(ARG(0));
    if (!f) RETC((uint32_t)EOF);
    char line[2048];
    if (!fgets(line, sizeof line, f)) RETC((uint32_t)EOF);
    RETC((uint32_t)guest_vsscanf(line, ARGS(1), g_esp + 12, 0));
}
static void shim_swscanf(void) {
    char s[2048], fmt[512];
    tm_w2u(ARG(0), s, sizeof s);
    tm_w2u(ARG(1), fmt, sizeof fmt);
    RETC((uint32_t)guest_vsscanf(s, fmt, g_esp + 12, 0));
}
static void shim_tmpfile(void) { RETC(fp_alloc(tmpfile())); }
static void shim_tmpnam(void) {
    static uint32_t s_cnt = 0, s_buf = 0;
    char tmp[64]; snprintf(tmp, sizeof tmp, "C:\\Temp\\fc3tmp_%u.tmp", ++s_cnt);
    if (ARG(0)) { strcpy((char *)G2H(ARG(0)), tmp); RETC(ARG(0)); }
    if (!s_buf) s_buf = tm_galloc(64);
    strcpy((char *)G2H(s_buf), tmp);
    RETC(s_buf);
}
static void shim__mbscmp(void)  { RETC((uint32_t)strcmp(ARGS(0), ARGS(1))); }
static void shim__mbsicmp(void) { RETC((uint32_t)strcasecmp(ARGS(0), ARGS(1))); }
static void shim__mbsnbcmp(void) { RETC((uint32_t)strncmp(ARGS(0), ARGS(1), ARG(2))); }
static void shim__mbsnbcpy(void) {
    uint32_t d = ARG(0), s = ARG(1), n = ARG(2);
    if (d && s && n) strncpy((char *)G2H(d), (const char *)G2H(s), n);
    RETC(d);
}
static void shim__mbsstr(void) { const char *r = strstr(ARGS(0), ARGS(1)); RETC(r ? H2G(r) : 0); }
static void shim_mbstowcs_s(void) {
    uint32_t pconv = ARG(0), dst = ARG(1), dsz = ARG(2), src_va = ARG(3), maxc = ARG(4);
    const char *src = ARGS(3);
    if (!src) { if (pconv) wr32(pconv, 0); RETC(EINVAL); }
    uint16_t tmp[2048];
    int n = tm_utf8_to_utf16(src, tmp, 2047);
    if (maxc != 0xFFFFFFFFu && (uint32_t)n > maxc) n = (int)maxc;
    if (dst && dsz) {
        uint32_t c = (uint32_t)n < dsz ? (uint32_t)n : dsz - 1;
        memcpy(G2H(dst), tmp, c * 2);
        wr16(dst + c * 2, 0);
        if (pconv) wr32(pconv, c + 1);
    } else if (pconv) {
        wr32(pconv, (uint32_t)n + 1);
    }
    RETC(0);
}
static void shim_wcstombs(void) {
    uint32_t dst = ARG(0), src = ARG(1), maxc = ARG(2);
    char tmp[4096];
    tm_w2u(src, tmp, sizeof tmp);
    size_t len = strlen(tmp);
    if (!dst) RETC((uint32_t)len);
    size_t c = len < maxc ? len : maxc;
    memcpy(G2H(dst), tmp, c);
    if (c < maxc) wr8(dst + (uint32_t)c, 0);
    RETC((uint32_t)c);
}
static void shim_localeconv(void) {
    static uint32_t lc_va = 0;
    if (!lc_va) {
        lc_va = tm_galloc(64);
        uint32_t dot = tm_gstrdup("."), empty = tm_gstrdup("");
        memset(G2H(lc_va), 0, 64);
        wr32(lc_va + 0, dot);   /* decimal_point */
        wr32(lc_va + 4, empty); /* thousands_sep */
        wr32(lc_va + 8, empty); /* grouping */
        for (uint32_t off = 12; off < 40; off += 4) wr32(lc_va + off, empty);
        memset((uint8_t *)G2H(lc_va) + 40, 127, 8); /* CHAR_MAX for frac_digits etc */
    }
    RETC(lc_va);
}
static void shim_remove(void) { char h[2048]; tm_path_to_host(ARGS(0), h, sizeof h); RETC((uint32_t)unlink(h)); }
static void shim_rename(void) { char a[2048], b[2048]; tm_path_to_host(ARGS(0), a, sizeof a); tm_path_to_host(ARGS(1), b, sizeof b); RETC((uint32_t)rename(a, b)); }
static void shim__utime64(void) { RETC(0); }

/* ---------------------------------------------------------------- time */
static void write_guest_tm(uint32_t dst, const struct tm *t) {
    wr32(dst + 0,  (uint32_t)t->tm_sec);
    wr32(dst + 4,  (uint32_t)t->tm_min);
    wr32(dst + 8,  (uint32_t)t->tm_hour);
    wr32(dst + 12, (uint32_t)t->tm_mday);
    wr32(dst + 16, (uint32_t)t->tm_mon);
    wr32(dst + 20, (uint32_t)t->tm_year);
    wr32(dst + 24, (uint32_t)t->tm_wday);
    wr32(dst + 28, (uint32_t)t->tm_yday);
    wr32(dst + 32, (uint32_t)t->tm_isdst);
}
static void read_guest_tm(uint32_t src, struct tm *t) {
    memset(t, 0, sizeof *t);
    t->tm_sec   = (int)rd32(src + 0);
    t->tm_min   = (int)rd32(src + 4);
    t->tm_hour  = (int)rd32(src + 8);
    t->tm_mday  = (int)rd32(src + 12);
    t->tm_mon   = (int)rd32(src + 16);
    t->tm_year  = (int)rd32(src + 20);
    t->tm_wday  = (int)rd32(src + 24);
    t->tm_yday  = (int)rd32(src + 28);
    t->tm_isdst = (int)rd32(src + 32);
}
static __thread uint32_t t_tm_buf = 0;
static void shim__time64(void) {
    int64_t now = (int64_t)time(NULL);
    if (ARG(0)) memcpy(G2H(ARG(0)), &now, 8);
    RETC64((uint64_t)now);
}
static void shim__difftime64(void) {
    int64_t t1 = (int64_t)arg_u64(0), t0 = (int64_t)arg_u64(2);
    RETC_ST0((double)(t1 - t0));
}
static void shim__gmtime64(void) {
    if (!t_tm_buf) t_tm_buf = tm_galloc(36);
    int64_t tv = 0; if (ARG(0)) memcpy(&tv, G2H(ARG(0)), 8);
    time_t tt = (time_t)tv; struct tm res; gmtime_r(&tt, &res);
    write_guest_tm(t_tm_buf, &res);
    RETC(t_tm_buf);
}
static void shim__localtime64(void) {
    if (!t_tm_buf) t_tm_buf = tm_galloc(36);
    int64_t tv = 0; if (ARG(0)) memcpy(&tv, G2H(ARG(0)), 8);
    time_t tt = (time_t)tv; struct tm res; localtime_r(&tt, &res);
    write_guest_tm(t_tm_buf, &res);
    RETC(t_tm_buf);
}
static void shim__localtime64_s(void) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (!dst || !src) RETC(EINVAL);
    int64_t tv = 0; memcpy(&tv, G2H(src), 8);
    time_t tt = (time_t)tv; struct tm res; localtime_r(&tt, &res);
    write_guest_tm(dst, &res);
    RETC(0);
}
static void shim__mktime64(void) {
    struct tm t; read_guest_tm(ARG(0), &t);
    time_t r = mktime(&t);
    write_guest_tm(ARG(0), &t);
    RETC64((uint64_t)(int64_t)r);
}
static void shim__mkgmtime64(void) {
    struct tm t; read_guest_tm(ARG(0), &t);
    time_t r = timegm(&t);
    write_guest_tm(ARG(0), &t);
    RETC64((uint64_t)(int64_t)r);
}
static void shim_strftime(void) {
    struct tm t; read_guest_tm(ARG(3), &t);
    RETC((uint32_t)strftime((char *)G2H(ARG(0)), ARG(1), ARGS(2), &t));
}
static void shim_clock(void) { RETC(tm_guest_tick_ms()); }

/* ---------------------------------------------------------------- threads */
static void shim__beginthreadex(void) {
    uint32_t stack = ARG(1), start = ARG(2), arg = ARG(3), flags = ARG(4), ptid = ARG(5);
    uint32_t tid = 0;
    uint32_t h = tm_create_thread(stack, start, arg, flags, &tid);
    if (ptid) wr32(ptid, tid);
    RETC(h);
}
static void shim__endthreadex(void) { tm_exit_thread(ARG(0)); }

/* MSVC 2010 CRT imports used by FC3.dll but not by the FC2 title. */
static void shim__gcvt(void) {
    double value = arg_f64(0);
    int digits = (int)ARG(2);
    uint32_t out = ARG(3);
    if (!out) RETC(0);
    if (digits < 1) digits = 1;
    if (digits > 64) digits = 64;
    snprintf((char *)G2H(out), 128, "%.*g", digits, value);
    RETC(out);
}
static void shim__wassert(void) {
    char expr[512] = "", file[1024] = "";
    if (ARG(0)) tm_w2u(ARG(0), expr, sizeof expr);
    if (ARG(1)) tm_w2u(ARG(1), file, sizeof file);
    tm_fatal("MSVCR100!_wassert: %s (%s:%u)", expr, file, ARG(2));
}
static void shim__splitpath(void) {
    const char *path = ARGS(0);
    uint32_t drive_out = ARG(1), dir_out = ARG(2), name_out = ARG(3), ext_out = ARG(4);
    char drive[4] = "", dir[256] = "", name[256] = "", ext[256] = "";
    if (path) {
        const char *p = path;
        if (p[0] && p[1] == ':') { drive[0] = p[0]; drive[1] = ':'; drive[2] = 0; p += 2; }
        const char *slash = strrchr(p, '/');
        const char *bslash = strrchr(p, '\\');
        if (bslash && (!slash || bslash > slash)) slash = bslash;
        const char *base = slash ? slash + 1 : p;
        if (slash) { size_t n = (size_t)(slash + 1 - p); if (n >= sizeof dir) n = sizeof dir - 1; memcpy(dir, p, n); dir[n] = 0; }
        const char *dot = strrchr(base, '.');
        if (dot && dot != base) {
            size_t n = (size_t)(dot - base); if (n >= sizeof name) n = sizeof name - 1;
            memcpy(name, base, n); name[n] = 0;
            snprintf(ext, sizeof ext, "%s", dot);
        } else snprintf(name, sizeof name, "%s", base);
    }
    if (drive_out) snprintf((char *)G2H(drive_out), 4, "%s", drive);
    if (dir_out) snprintf((char *)G2H(dir_out), 256, "%s", dir);
    if (name_out) snprintf((char *)G2H(name_out), 256, "%s", name);
    if (ext_out) snprintf((char *)G2H(ext_out), 256, "%s", ext);
    RETC(0);
}

/* ---------------------------------------------------------------- registration */
#define C(n) { "msvcr100.dll", #n, shim_##n }, { "msvcr80.dll", #n, shim_##n }
#define CX(sym, fn) { "msvcr100.dll", sym, fn }, { "msvcr80.dll", sym, fn }
static const tm_shim_def msvcr80_shims[] = {
    CX("??0exception@std@@QAE@ABQBD@Z", shim_exc_ctor_str),
    CX("??0exception@std@@QAE@ABV01@@Z", shim_exc_ctor_copy),
    CX("??0exception@std@@QAE@XZ", shim_exc_ctor_default),
    CX("??1exception@std@@UAE@XZ", shim_exc_dtor),
    CX("?what@exception@std@@UBEPBDXZ", shim_exc_what),
    CX("??2@YAPAXI@Z", shim_malloc),
    CX("??3@YAXPAX@Z", shim_free),
    CX("??_U@YAPAXI@Z", shim_malloc),
    CX("??_V@YAXPAX@Z", shim_free),
    CX("?_type_info_dtor_internal_method@type_info@@QAEXXZ", shim_type_info_dtor),
    CX("?terminate@@YAXXZ", shim_terminate),
    C(_CIacos), C(_CIasin), C(_CIatan), C(_CIatan2), C(_CIcos), C(_CIcosh), C(_CIexp), C(_CIfmod),
    C(_CIlog), C(_CIlog10), C(_CIpow), C(_CIsin), C(_CIsinh), C(_CIsqrt), C(_CItan), C(_CItanh),
    C(_CxxThrowException), C(__CppXcptFilter), C(__CxxFrameHandler3), C(_XcptFilter),
    C(__clean_type_info_names_internal), C(__dllonexit), C(__iob_func),
    C(__getmainargs), C(__p__commode), C(__p__fmode), C(__set_app_type), C(__setusermatherr),
    C(__libm_sse2_acos), C(__libm_sse2_asin), C(__libm_sse2_atan), C(__libm_sse2_atan2),
    C(__libm_sse2_cos), C(__libm_sse2_exp), C(__libm_sse2_log), C(__libm_sse2_log10),
    C(__libm_sse2_pow), C(__libm_sse2_sin), C(__libm_sse2_tan),
    C(__libm_sse2_acosf), C(__libm_sse2_asinf), C(__libm_sse2_atanf), C(__libm_sse2_cosf),
    C(__libm_sse2_expf), C(__libm_sse2_log10f), C(__libm_sse2_logf), C(__libm_sse2_powf),
    C(__libm_sse2_sinf), C(__libm_sse2_tanf),
    C(_aligned_free), C(_aligned_malloc), C(_aligned_msize), C(_aligned_realloc), C(_amsg_exit), C(_atoi64),
    C(_gcvt), C(_wassert), C(_splitpath), C(fopen_s),
    C(_beginthreadex), C(_cexit), C(_chmod), C(_clearfp), C(_close),
    C(_configthreadlocale), C(_controlfp), C(_controlfp_s), C(_crt_debugger_hook),
    C(_decode_pointer), C(_difftime64), C(_encode_pointer), C(_encoded_null),
    C(_endthreadex), C(_errno), C(_except_handler3), C(_except_handler4_common),
    C(_exit), C(_fdopen), C(_fileno), C(_finite), C(_fsopen), C(_fstat64),
    C(_get_heap_handle), C(_getch), C(_getcwd), C(_gmtime64), C(_initterm), C(_initterm_e),
    C(_invalid_parameter_noinfo), C(_invoke_watson), C(_ismbblead), C(_isnan),
    C(_itoa), C(_itoa_s), C(_itow), C(_localtime64), C(_localtime64_s),
    C(_lock), C(_lseeki64), C(_malloc_crt), C(_mbscmp), C(_mbsicmp), C(_mbsnbcmp),
    C(_mbsnbcpy), C(_mbsstr), C(_memicmp), C(_mkdir), C(_mkgmtime64), C(_mktime64),
    C(_msize), C(_onexit), C(_open), C(_pclose), C(_popen), C(_purecall), C(_read),
    C(_recalloc), C(_setjmp3), C(_setmode),
    C(_snprintf), C(_snprintf_s), C(_stat64), C(_stat64i32), C(_strdup), C(_stricmp), C(_strlwr),
    C(_strnicmp), C(_strtoi64), C(_strtoui64), C(_strupr), C(_time64),
    C(_unlock), C(_utime64), C(_vscprintf), C(_vsnprintf), C(_vsnprintf_s),
    C(_vsnwprintf), C(_vswprintf), C(_vswprintf_c_l), C(_wcslwr), C(_wtoi),
    C(abort), C(atof), C(atoi), C(atol), C(calloc), C(ceil), C(clearerr), C(clock), C(cos), C(exit),
    C(fabs), C(fclose), C(feof), C(ferror), C(fflush), C(fgets), C(floor), C(fopen), C(fprintf), C(fputc), C(fputs),
    C(fread), C(free), C(freopen), C(frexp), C(fscanf), C(fseek), C(ftell), C(fwrite), C(getc), C(getenv),
    C(isalnum), C(isalpha), C(iscntrl), C(isdigit), C(islower), C(ispunct),
    C(isspace), C(isupper), C(isxdigit), C(ldexp), C(ldiv), C(localeconv), C(longjmp),
    C(malloc), C(mbstowcs_s), C(memchr), C(memcmp), C(memcpy), C(memcpy_s), C(memmove), C(memmove_s), C(memset),
    C(modf), C(perror), C(pow), C(printf), C(qsort), C(rand), C(realloc), C(remove), C(rename),
    C(setlocale), C(setvbuf), C(signal), C(sin), C(sprintf), C(sprintf_s), C(srand), C(sscanf), C(sscanf_s),
    C(strcat_s), C(strchr), C(strcmp), C(strcoll), C(strcpy), C(strcpy_s), C(strcspn),
    C(strerror), C(strftime), C(strlen), C(strncat), C(strncmp), C(strncpy),
    C(strncpy_s), C(strnlen), C(strpbrk), C(strrchr), C(strstr), C(strtod),
    C(strtok), C(strtok_s), C(strtol), C(strtoul), C(swscanf), C(system), C(tmpfile), C(tmpnam),
    C(tolower), C(toupper), C(towlower), C(towupper), C(ungetc), C(vfprintf), C(vsprintf), C(vsprintf_s),
    C(wcscspn), C(wcslen), C(wcsncpy), C(wcsstr), C(wcstombs),
};
#undef C
#undef CX

void fc2_msvcrt_register(void) {
    tm_register_shims(msvcr80_shims, sizeof msvcr80_shims / sizeof msvcr80_shims[0]);
    /* Data imports (allocated in guest RAM once memory is initialized) */
    g_fmode_va = tm_galloc(4); wr32(g_fmode_va, 0x8000u); /* _O_BINARY */
    g_commode_va = tm_galloc(4); wr32(g_commode_va, 0);
    const char *extra_cmd = getenv("TM_CMDLINE");
    char cmd_buf[1024];
    snprintf(cmd_buf, sizeof cmd_buf, "\"C:\\FarCry3\\bin\\farcry3.exe\"%s%s",
             (extra_cmd && *extra_cmd) ? " " : "", (extra_cmd && *extra_cmd) ? extra_cmd : "");
    g_acmdln_va = tm_galloc(4); wr32(g_acmdln_va, tm_gstrdup(cmd_buf));
    TM_INFO("[localization] CRT _acmdln=%s", cmd_buf);
    g_adjust_fdiv_va = tm_galloc(4); wr32(g_adjust_fdiv_va, 0);
    g_sys_nerr_va = tm_galloc(4); wr32(g_sys_nerr_va, 43);
    uint32_t huge_va = tm_galloc(8); double huge_val = HUGE_VAL; memcpy(G2H(huge_va), &huge_val, 8);
    g_std_exc_vtable = tm_galloc(8);
    wr32(g_std_exc_vtable + 0, tm_import_va("msvcr100.dll", "??1exception@std@@UAE@XZ", 0));
    wr32(g_std_exc_vtable + 4, tm_import_va("msvcr100.dll", "?what@exception@std@@UBEPBDXZ", 0));
    const char *crts[2] = { "msvcr100.dll", "msvcr80.dll" };
    for (int i = 0; i < 2; i++) {
        tm_register_data_import(crts[i], "_acmdln", g_acmdln_va);
        tm_register_data_import(crts[i], "_adjust_fdiv", g_adjust_fdiv_va);
        tm_register_data_import(crts[i], "__sys_nerr", g_sys_nerr_va);
        tm_register_data_import(crts[i], "_commode", g_commode_va);
        tm_register_data_import(crts[i], "_fmode", g_fmode_va);
        tm_register_data_import(crts[i], "_HUGE", huge_va);
    }
}
