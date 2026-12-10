/*
 * fc3_win32_extra.c - Additional Win32 shims required by Far Cry 3 (FC3.dll):
 * Win32 Fibers (pthread+condvar handoff, works on Linux x86-64 & Android arm64),
 * Kernel32, Advapi32, User32, OLE32, SHLWAPI, IPHLPAPI, WS2_32.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>

extern int tm_machine_held(void);
extern int tm_parallel_jit_enabled(void);
extern void *tm_thread_get_self(void);
extern void  tm_thread_set_self(void *p);

/* ---------------------------------------------------------------- Win32 Fibers */
typedef struct fc3_fiber {
    uint32_t handle_va;     /* guest-visible LPVOID (also stores fiber data at +0) */
    uint32_t start_va;      /* guest LPFIBER_START_ROUTINE */
    uint32_t param;         /* guest LPVOID lpParameter */
    uint32_t stack_size;
    uint32_t stack_lo;
    uint32_t stack_hi;
    uint32_t seh;           /* saved NT_TIB ExceptionList (fs:[0]) */
    void    *owner_self;    /* borrowed tm_thread* of the OS thread currently executing this fiber */
    uint32_t owner_fs;      /* borrowed TEB (g_fs_base) of the OS thread */
    int is_main;            /* 1 if created by ConvertThreadToFiber */
    int active;             /* 1 when this fiber is allowed to run */
    int dead;               /* 1 when DeleteFiber requests exit */
    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
} fc3_fiber;

#define MAX_FIBERS 128
static fc3_fiber *g_fibers[MAX_FIBERS];
static pthread_mutex_t g_fiber_tab_mu = PTHREAD_MUTEX_INITIALIZER;
static __thread fc3_fiber *t_cur_fiber = NULL;

static fc3_fiber *fiber_lookup(uint32_t va) {
    pthread_mutex_lock(&g_fiber_tab_mu);
    fc3_fiber *res = NULL;
    for (int i = 0; i < MAX_FIBERS; i++) {
        if (g_fibers[i] && g_fibers[i]->handle_va == va) { res = g_fibers[i]; break; }
    }
    pthread_mutex_unlock(&g_fiber_tab_mu);
    return res;
}

static void fiber_restore_tib(fc3_fiber *f) {
    tm_thread_set_self(f->owner_self);
    g_fs_base = f->owner_fs;
    if (g_fs_base) {
        wr32(g_fs_base + 0x00u, f->seh);
        if (f->stack_hi) wr32(g_fs_base + 0x04u, f->stack_hi);
        if (f->stack_lo) wr32(g_fs_base + 0x08u, f->stack_lo);
        wr32(g_fs_base + 0x10u, f->handle_va);
    }
    t_cur_fiber = f;
}

static void *fiber_thread_main(void *arg) {
    fc3_fiber *f = (fc3_fiber *)arg;
    pthread_mutex_lock(&f->mu);
    while (!f->active && !f->dead) pthread_cond_wait(&f->cv, &f->mu);
    int dead = f->dead;
    pthread_mutex_unlock(&f->mu);
    if (dead) return NULL;

    /* Bind this pthread's own guest RecompCpu, then borrow the caller thread's TEB/TID/TLS */
    uint32_t ssz = f->stack_size ? f->stack_size : (512u * 1024u);
    if (ssz < 256u * 1024u) ssz = 256u * 1024u;
    tm_machine_lock();
    uint32_t stack_va = tm_galloc(ssz);
    f->stack_lo = stack_va;
    f->stack_hi = stack_va + ssz;
    f->seh = 0xFFFFFFFFu;
    g_esp = (f->stack_hi - 64u) & ~15u;
    g_ebp = 0;
    g_fpu_cw = 0x027F;
    g_mxcsr = 0x1F80;
    fiber_restore_tib(f);
#ifdef AC_LAZY_JIT
    if (tm_parallel_jit_enabled()) tm_machine_unlock();
#endif
    tm_call_guest(f->start_va, 1, f->param);
    if (!tm_machine_held()) tm_machine_lock();
    tm_gfree(stack_va);
    tm_machine_unlock();
    return NULL;
}

static void shim_ConvertThreadToFiber(void) {
    uint32_t param = ARG(0);
    if (t_cur_fiber) {
        wr32(t_cur_fiber->handle_va, param);
        if (g_fs_base) wr32(g_fs_base + 0x10u, t_cur_fiber->handle_va);
        RET(t_cur_fiber->handle_va, 1);
    }
    fc3_fiber *f = (fc3_fiber *)calloc(1, sizeof *f);
    f->handle_va = tm_galloc(16);
    wr32(f->handle_va, param);
    f->param = param;
    f->owner_self = tm_thread_get_self();
    f->owner_fs = g_fs_base;
    if (g_fs_base) {
        f->seh = rd32(g_fs_base + 0x00u);
        f->stack_hi = rd32(g_fs_base + 0x04u);
        f->stack_lo = rd32(g_fs_base + 0x08u);
        wr32(g_fs_base + 0x10u, f->handle_va);
    }
    f->is_main = 1;
    f->active = 1;
    pthread_mutex_init(&f->mu, NULL);
    pthread_cond_init(&f->cv, NULL);
    pthread_mutex_lock(&g_fiber_tab_mu);
    for (int i = 0; i < MAX_FIBERS; i++) {
        if (!g_fibers[i]) { g_fibers[i] = f; break; }
    }
    pthread_mutex_unlock(&g_fiber_tab_mu);
    t_cur_fiber = f;
    RET(f->handle_va, 1);
}

static void shim_ConvertFiberToThread(void) {
    if (t_cur_fiber && t_cur_fiber->is_main) {
        fc3_fiber *f = t_cur_fiber;
        t_cur_fiber = NULL;
        pthread_mutex_lock(&g_fiber_tab_mu);
        for (int i = 0; i < MAX_FIBERS; i++) if (g_fibers[i] == f) g_fibers[i] = NULL;
        pthread_mutex_unlock(&g_fiber_tab_mu);
        tm_gfree(f->handle_va);
        pthread_cond_destroy(&f->cv);
        pthread_mutex_destroy(&f->mu);
        free(f);
    }
    if (g_fs_base) wr32(g_fs_base + 0x10u, 0);
    RET(1, 0);
}

static void shim_CreateFiber(void) {
    uint32_t ssz = ARG(0), start = ARG(1), param = ARG(2);
    fc3_fiber *f = (fc3_fiber *)calloc(1, sizeof *f);
    f->handle_va = tm_galloc(16);
    wr32(f->handle_va, param);
    f->start_va = start;
    f->param = param;
    f->stack_size = ssz;
    f->is_main = 0;
    f->active = 0;
    pthread_mutex_init(&f->mu, NULL);
    pthread_cond_init(&f->cv, NULL);
    pthread_mutex_lock(&g_fiber_tab_mu);
    for (int i = 0; i < MAX_FIBERS; i++) {
        if (!g_fibers[i]) { g_fibers[i] = f; break; }
    }
    pthread_mutex_unlock(&g_fiber_tab_mu);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 8u << 20);
    pthread_create(&f->th, &a, fiber_thread_main, f);
    pthread_attr_destroy(&a);
    RET(f->handle_va, 3);
}

static void shim_SwitchToFiber(void) {
    uint32_t dst_va = ARG(0);
    fc3_fiber *dst = fiber_lookup(dst_va);
    fc3_fiber *cur = t_cur_fiber;
    if (!dst || dst == cur || !cur) RET(0, 1);

    /* Save current fiber's TIB/SEH and hand off this OS thread's TEB/TID/TLS to dst */
    void *os_self = tm_thread_get_self();
    uint32_t os_fs = g_fs_base;
    cur->owner_self = os_self;
    cur->owner_fs = os_fs;
    if (os_fs) {
        cur->seh = rd32(os_fs + 0x00u);
        cur->stack_hi = rd32(os_fs + 0x04u);
        cur->stack_lo = rd32(os_fs + 0x08u);
    }

    int held = tm_machine_held();
    if (held) tm_machine_unlock();

    pthread_mutex_lock(&cur->mu);
    cur->active = 0;
    pthread_mutex_unlock(&cur->mu);

    pthread_mutex_lock(&dst->mu);
    dst->owner_self = os_self;
    dst->owner_fs = os_fs;
    dst->active = 1;
    pthread_cond_signal(&dst->cv);
    pthread_mutex_unlock(&dst->mu);

    pthread_mutex_lock(&cur->mu);
    while (!cur->active && !cur->dead) pthread_cond_wait(&cur->cv, &cur->mu);
    pthread_mutex_unlock(&cur->mu);

    if (held) tm_machine_lock();
    fiber_restore_tib(cur);
    RET(0, 1);
}

static void shim_DeleteFiber(void) {
    uint32_t va = ARG(0);
    fc3_fiber *f = fiber_lookup(va);
    if (f && f != t_cur_fiber) {
        pthread_mutex_lock(&g_fiber_tab_mu);
        for (int i = 0; i < MAX_FIBERS; i++) if (g_fibers[i] == f) g_fibers[i] = NULL;
        pthread_mutex_unlock(&g_fiber_tab_mu);
        if (!f->is_main) {
            pthread_mutex_lock(&f->mu);
            f->dead = 1;
            pthread_cond_signal(&f->cv);
            pthread_mutex_unlock(&f->mu);
            pthread_join(f->th, NULL);
        }
        tm_gfree(f->handle_va);
        pthread_cond_destroy(&f->cv);
        pthread_mutex_destroy(&f->mu);
        free(f);
    }
    RET(0, 1);
}

/* ---------------------------------------------------------------- Kernel32 / Advapi32 / OLE32 */
static uint32_t fc3_langid(void) {
    const char *lang = getenv("AC_LANGUAGE");
    if (!lang) return 0x0409u;
    if (!strcasecmp(lang, "Russian") || !strcasecmp(lang, "ru")) return 0x0419u;
    if (!strcasecmp(lang, "German") || !strcasecmp(lang, "de")) return 0x0407u;
    if (!strcasecmp(lang, "French") || !strcasecmp(lang, "fr")) return 0x040Cu;
    if (!strcasecmp(lang, "Italian") || !strcasecmp(lang, "it")) return 0x0410u;
    if (!strcasecmp(lang, "Spanish") || !strcasecmp(lang, "es")) return 0x0C0Au;
    return 0x0409u;
}
static const char *fc3_locale_text(uint32_t type) {
    const char *lang = getenv("AC_LANGUAGE");
    int ru = lang && (!strcasecmp(lang, "Russian") || !strcasecmp(lang, "ru"));
    int de = lang && (!strcasecmp(lang, "German") || !strcasecmp(lang, "de"));
    int fr = lang && (!strcasecmp(lang, "French") || !strcasecmp(lang, "fr"));
    int it = lang && (!strcasecmp(lang, "Italian") || !strcasecmp(lang, "it"));
    int es = lang && (!strcasecmp(lang, "Spanish") || !strcasecmp(lang, "es"));
    switch (type & 0xFFFFu) {
        case 0x0002u: /* LOCALE_SLANGUAGE */
            if (ru) return "Russian (Russia)";
            if (de) return "German (Germany)";
            if (fr) return "French (France)";
            if (it) return "Italian (Italy)";
            if (es) return "Spanish (Spain)";
            return "English (United States)";
        case 0x1001u: /* LOCALE_SENGLANGUAGE */
            if (ru) return "Russian";
            if (de) return "German";
            if (fr) return "French";
            if (it) return "Italian";
            if (es) return "Spanish";
            return "English";
        case 0x0003u: /* LOCALE_SABBREVLANGNAME */
            if (ru) return "RUS";
            if (de) return "DEU";
            if (fr) return "FRA";
            if (it) return "ITA";
            if (es) return "ESN";
            return "ENU";
        case 0x0059u: return ru ? "ru" : de ? "de" : fr ? "fr" : it ? "it" : es ? "es" : "en";
        case 0x005Au: return ru ? "RU" : de ? "DE" : fr ? "FR" : it ? "IT" : es ? "ES" : "US";
        case 0x005Cu: return ru ? "ru-RU" : de ? "de-DE" : fr ? "fr-FR" : it ? "it-IT" : es ? "es-ES" : "en-US";
        default: return NULL;
    }
}
static void shim_GetLocaleInfoA(void) {
    const char *value = fc3_locale_text(ARG(1));
    uint32_t out = ARG(2), cap = ARG(3);
    if (!value) { tm_set_last_error(1004); RET(0, 4); }
    uint32_t need = (uint32_t)strlen(value) + 1u;
    if (!out || cap < need) { tm_set_last_error(122); RET(0, 4); }
    memcpy(G2H(out), value, need);
    RET(need, 4);
}
static void shim_GetLocaleInfoW(void) {
    const char *value = fc3_locale_text(ARG(1));
    uint32_t out = ARG(2), cap = ARG(3);
    if (!value) { tm_set_last_error(1004); RET(0, 4); }
    uint32_t need = (uint32_t)strlen(value) + 1u;
    if (!out || cap < need) { tm_set_last_error(122); RET(0, 4); }
    tm_u2w(value, out, (int)cap);
    RET(need, 4);
}
static void shim_GetUserDefaultLocaleName(void) {
    const char *value = fc3_locale_text(0x005Cu);
    uint32_t out = ARG(0), cap = ARG(1);
    uint32_t need = (uint32_t)strlen(value) + 1u;
    if (!out || cap < need) { tm_set_last_error(122); RET(0, 2); }
    tm_u2w(value, out, (int)cap);
    RET(need, 2);
}
static void shim_GetSystemDefaultLocaleName(void) {
    shim_GetUserDefaultLocaleName();
}
static void shim_GetLocaleInfoEx(void) {
    const char *value = fc3_locale_text(ARG(1));
    uint32_t out = ARG(2), cap = ARG(3);
    if (!value) { tm_set_last_error(1004); RET(0, 4); }
    uint32_t need = (uint32_t)strlen(value) + 1u;
    if (!out || cap < need) { tm_set_last_error(122); RET(0, 4); }
    tm_u2w(value, out, (int)cap);
    RET(need, 4);
}
static void shim_GetUserDefaultLangID(void) { uint32_t id = fc3_langid(); TM_INFO("[localization] GetUserDefaultLangID -> 0x%04X", id); RET(id, 0); }
static void shim_GetSystemDefaultLangID(void) { uint32_t id = fc3_langid(); TM_INFO("[localization] GetSystemDefaultLangID -> 0x%04X", id); RET(id, 0); }
static void shim_GetUserDefaultUILanguage(void) { uint32_t id = fc3_langid(); TM_INFO("[localization] GetUserDefaultUILanguage -> 0x%04X", id); RET(id, 0); }
static void shim_GetSystemDefaultUILanguage(void) { uint32_t id = fc3_langid(); TM_INFO("[localization] GetSystemDefaultUILanguage -> 0x%04X", id); RET(id, 0); }
static void shim_GetUserDefaultLCID(void) { uint32_t id = fc3_langid(); TM_INFO("[localization] GetUserDefaultLCID -> 0x%04X", id); RET(id, 0); }
static void shim_GetSystemDefaultLCID(void) { uint32_t id = fc3_langid(); TM_INFO("[localization] GetSystemDefaultLCID -> 0x%04X", id); RET(id, 0); }
static void shim_GetThreadLocale(void) { uint32_t id = fc3_langid(); RET(id, 0); }
static void shim_HeapValidate(void) { RET(1, 3); }
static void shim_VariantChangeType(void) { RET(0x80020005u /* DISP_E_TYPEMISMATCH */, 4); }
static void shim_GetErrorInfo(void) { if (ARG(1)) wr32(ARG(1), 0); RET(1 /* S_FALSE */, 2); }
static void shim_SetErrorInfo(void) { RET(0 /* S_OK */, 2); }
static void shim_CreateErrorInfo(void) { if (ARG(0)) wr32(ARG(0), 0); RET(0x80004001u, 1); }
static void shim_SetProcessAffinityMask(void) { RET(1, 2); }
static void shim_SetThreadContext(void) { RET(0, 2); }
static void shim_SetThreadIdealProcessor(void) { RET(0, 2); }

/* FC3 reads its installation Language value from the Ubisoft registry key on
 * some PC builds before it evaluates -language=. Provide a tiny isolated
 * virtual key; never expose or read the Android host registry. */
#define FC3_REGISTRY_KEY 0xF3C30001u
static int fc3_is_language_key(const char *path) {
    return path && strcasestr(path, "ubisoft") && strcasestr(path, "far cry 3");
}
static int fc3_is_language_value(const char *name) {
    return name && (!strcasecmp(name, "Language") || !strcasecmp(name, "SKU"));
}
static const char *fc3_registry_value(const char *name) {
    if (name && !strcasecmp(name, "SKU")) {
        const char *lang = getenv("AC_LANGUAGE");
        return lang && (!strcasecmp(lang, "Russian") || !strcasecmp(lang, "ru")) ? "RUS" : "US";
    }
    const char *lang = getenv("AC_LANGUAGE");
    return (lang && *lang) ? lang : "English";
}
static void shim_RegOpenKeyA(void) {
    char subkey[512]; snprintf(subkey, sizeof subkey, "%s", ARGS(1) ? ARGS(1) : "");
    uint32_t out = ARG(2);
    if (out) wr32(out, fc3_is_language_key(subkey) ? FC3_REGISTRY_KEY : 0);
    if (fc3_is_language_key(subkey)) {
        TM_INFO("[localization] RegOpenKeyA(%s) -> virtual FC3 key", subkey);
        RET(0 /* ERROR_SUCCESS */, 3);
    }
    RET(2 /* ERROR_FILE_NOT_FOUND */, 3);
}
static void shim_RegOpenKeyW(void) {
    char subkey[512]; tm_w2u(ARG(1), subkey, sizeof subkey);
    uint32_t out = ARG(2);
    if (out) wr32(out, fc3_is_language_key(subkey) ? FC3_REGISTRY_KEY : 0);
    if (fc3_is_language_key(subkey)) {
        TM_INFO("[localization] RegOpenKeyW(%s) -> virtual FC3 key", subkey);
        RET(0, 3);
    }
    RET(2, 3);
}
static void shim_RegOpenKeyExA(void) {
    char subkey[512]; snprintf(subkey, sizeof subkey, "%s", ARGS(1) ? ARGS(1) : "");
    uint32_t out = ARG(4);
    if (out) wr32(out, fc3_is_language_key(subkey) ? FC3_REGISTRY_KEY : 0);
    if (fc3_is_language_key(subkey)) {
        TM_INFO("[localization] RegOpenKeyExA(%s) -> virtual FC3 key", subkey);
        RET(0, 5);
    }
    RET(2, 5);
}
static void shim_RegOpenKeyExW(void) {
    char subkey[512]; tm_w2u(ARG(1), subkey, sizeof subkey);
    uint32_t out = ARG(4);
    if (out) wr32(out, fc3_is_language_key(subkey) ? FC3_REGISTRY_KEY : 0);
    if (fc3_is_language_key(subkey)) {
        TM_INFO("[localization] RegOpenKeyExW(%s) -> virtual FC3 key", subkey);
        RET(0, 5);
    }
    RET(2, 5);
}
static uint32_t fc3_reg_query_a(uint32_t key, const char *name, uint32_t type, uint32_t data, uint32_t size) {
    if (key != FC3_REGISTRY_KEY || !fc3_is_language_value(name)) return 2;
    const char *value = fc3_registry_value(name);
    uint32_t required = (uint32_t)strlen(value) + 1u;
    if (type) wr32(type, 1u /* REG_SZ */);
    if (!size) return 87u /* ERROR_INVALID_PARAMETER */;
    uint32_t cap = rd32(size);
    if (!data) { wr32(size, required); return 0; }
    if (cap < required) { wr32(size, required); return 234u /* ERROR_MORE_DATA */; }
    memcpy(G2H(data), value, required);
    wr32(size, required);
    TM_INFO("[localization] registry %s=%s", name, value);
    return 0;
}
static uint32_t fc3_reg_query_w(uint32_t key, uint32_t name_va, uint32_t type, uint32_t data, uint32_t size) {
    char name[128]; tm_w2u(name_va, name, sizeof name);
    if (key != FC3_REGISTRY_KEY || !fc3_is_language_value(name)) return 2;
    const char *value = fc3_registry_value(name);
    uint32_t required = ((uint32_t)strlen(value) + 1u) * 2u;
    if (type) wr32(type, 1u /* REG_SZ */);
    if (!size) return 87u;
    uint32_t cap = rd32(size);
    if (!data) { wr32(size, required); return 0; }
    if (cap < required) { wr32(size, required); return 234u; }
    tm_u2w(value, data, (int)(cap / 2u));
    wr32(size, required);
    TM_INFO("[localization] registry Language=%s", value);
    return 0;
}
static void shim_RegQueryValueExA(void) {
    uint32_t result = fc3_reg_query_a(ARG(0), ARGS(1), ARG(3), ARG(4), ARG(5));
    RET(result, 6);
}
static void shim_RegQueryValueExW(void) {
    uint32_t result = fc3_reg_query_w(ARG(0), ARG(1), ARG(3), ARG(4), ARG(5));
    RET(result, 6);
}
static void shim_RegCloseKey(void) { RET(0, 1); }
/* GDI+ ICM stream decoding is not available in the headless runtime. */
static void shim_GdipCreateBitmapFromStreamICM(void) {
    if (ARG(1)) wr32(ARG(1), 0);
    TM_WARN("GDI+ GdipCreateBitmapFromStreamICM: color-managed stream decode unavailable");
    RET(6 /* NotImplemented */, 2);
}
static void shim_CoTaskMemAlloc(void) {
    uint32_t cb = ARG(0);
    RET(tm_galloc(cb ? cb : 1), 1);
}

/* ---------------------------------------------------------------- SHLWAPI */
static void shim_PathCanonicalizeW(void) {
    uint32_t dst = ARG(0), src = ARG(1);
    if (!dst || !src) RET(0, 2);
    char in[1024]; tm_w2u(src, in, sizeof in);
    /* Collapse /./ and /../ while preserving backslashes */
    char *parts[128]; int n = 0;
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", in);
    int has_drive = (tmp[0] && tmp[1] == ':');
    int leading_bs = (!has_drive && (tmp[0] == '\\' || tmp[0] == '/'));
    char *start = has_drive ? tmp + 2 : tmp;
    for (char *p = start; *p; p++) if (*p == '/') *p = '\\';
    char *sv = NULL;
    for (char *t = strtok_r(start, "\\", &sv); t; t = strtok_r(NULL, "\\", &sv)) {
        if (!strcmp(t, ".")) continue;
        if (!strcmp(t, "..")) { if (n > 0) n--; continue; }
        if (n < 128) parts[n++] = t;
    }
    char out[1024]; size_t pos = 0;
    if (has_drive) { out[pos++] = tmp[0]; out[pos++] = ':'; }
    if (has_drive || leading_bs) out[pos++] = '\\';
    for (int i = 0; i < n && pos + 2 < sizeof out; i++) {
        if (i > 0) out[pos++] = '\\';
        pos += (size_t)snprintf(out + pos, sizeof out - pos, "%s", parts[i]);
    }
    out[pos] = 0;
    tm_u2w(out, dst, 260);
    RET(1, 2);
}

/* ---------------------------------------------------------------- User32 */
static void shim_LockWorkStation(void) { RET(0, 0); }
static void shim_RegisterDeviceNotificationA(void) { RET(0x63000001u, 3); }
static void shim_SetWindowLongA(void) { RET(0, 3); }
static void shim_ToUnicodeEx(void) {
    uint32_t vk = ARG(0), out_buf = ARG(3), cch = ARG(4);
    if (vk >= 0x20 && vk <= 0x7E && out_buf && cch >= 1) {
        wr16(out_buf, (uint16_t)vk);
        if (cch >= 2) wr16(out_buf + 2, 0);
        RET(1, 7);
    }
    RET(0, 7);
}

/* ---------------------------------------------------------------- IPHLPAPI / WS2_32 */
static void shim_GetBestInterfaceEx(void) { RET(1231 /* ERROR_NETWORK_UNREACHABLE */, 2); }
static void shim_GetBestRoute(void)       { RET(1231, 3); }
static void shim_GetIpAddrTable(void) {
    uint32_t buf = ARG(0), szp = ARG(1);
    if (!szp) RET(87, 3);
    if (!buf || rd32(szp) < 4) { wr32(szp, 4); RET(122, 3); }
    wr32(buf, 0); /* dwNumEntries = 0 */
    RET(0, 3);
}
static void shim_wsock_getpeername(void) { RET(0xFFFFFFFFu, 3); }
static void shim_wsock_shutdown(void)    { RET(0, 2); }
static void shim_wsock_WSAAsyncSelect(void) { RET(0, 4); }
static void shim_getnameinfo(void) {
    /* getnameinfo(sa, salen, host, hostlen, serv, servlen, flags) : 7 stdcall args */
    uint32_t sa_va = ARG(0), host_va = ARG(2), host_len = ARG(3), serv_va = ARG(4), serv_len = ARG(5);
    if (sa_va && rd16(sa_va) == 2 /* AF_INET */) {
        if (host_va && host_len) {
            struct in_addr ia; memcpy(&ia, G2H(sa_va + 4), 4);
            snprintf((char *)G2H(host_va), host_len, "%s", inet_ntoa(ia));
        }
        if (serv_va && serv_len) {
            uint16_t port = ntohs(rd16(sa_va + 2));
            snprintf((char *)G2H(serv_va), serv_len, "%u", port);
        }
        RET(0, 7);
    }
    RET(11001 /* WSAHOST_NOT_FOUND */, 7);
}

static const tm_shim_def fc3_win32_extra_shims[] = {
    TM_SHIM("kernel32.dll", ConvertThreadToFiber),
    TM_SHIM("kernel32.dll", ConvertFiberToThread),
    TM_SHIM("kernel32.dll", CreateFiber),
    TM_SHIM("kernel32.dll", SwitchToFiber),
    TM_SHIM("kernel32.dll", DeleteFiber),
    TM_SHIM("kernel32.dll", GetLocaleInfoA),
    TM_SHIM("kernel32.dll", GetLocaleInfoW),
    TM_SHIM("kernel32.dll", GetLocaleInfoEx),
    TM_SHIM("kernel32.dll", GetUserDefaultLocaleName),
    TM_SHIM("kernel32.dll", GetSystemDefaultLocaleName),
    TM_SHIM("kernel32.dll", GetUserDefaultLangID),
    TM_SHIM("kernel32.dll", GetSystemDefaultLangID),
    TM_SHIM("kernel32.dll", GetUserDefaultUILanguage),
    TM_SHIM("kernel32.dll", GetSystemDefaultUILanguage),
    TM_SHIM("kernel32.dll", GetUserDefaultLCID),
    TM_SHIM("kernel32.dll", GetSystemDefaultLCID),
    TM_SHIM("kernel32.dll", GetThreadLocale),
    TM_SHIM("kernel32.dll", HeapValidate),
    { "oleaut32.dll", "#12",  shim_VariantChangeType },
    { "oleaut32.dll", "#200", shim_GetErrorInfo },
    { "oleaut32.dll", "#201", shim_SetErrorInfo },
    { "oleaut32.dll", "#202", shim_CreateErrorInfo },
    TM_SHIM("gdiplus.dll", GdipCreateBitmapFromStreamICM),
    TM_SHIM("kernel32.dll", SetProcessAffinityMask),
    TM_SHIM("kernel32.dll", SetThreadContext),
    TM_SHIM("kernel32.dll", SetThreadIdealProcessor),
    TM_SHIM("advapi32.dll", RegOpenKeyA),
    TM_SHIM("advapi32.dll", RegOpenKeyW),
    TM_SHIM("advapi32.dll", RegOpenKeyExA),
    TM_SHIM("advapi32.dll", RegOpenKeyExW),
    TM_SHIM("advapi32.dll", RegQueryValueExA),
    TM_SHIM("advapi32.dll", RegQueryValueExW),
    TM_SHIM("advapi32.dll", RegCloseKey),
    TM_SHIM("ole32.dll",    CoTaskMemAlloc),
    TM_SHIM("shlwapi.dll",  PathCanonicalizeW),
    TM_SHIM("user32.dll",   LockWorkStation),
    TM_SHIM("user32.dll",   RegisterDeviceNotificationA),
    TM_SHIM("user32.dll",   SetWindowLongA),
    TM_SHIM("user32.dll",   ToUnicodeEx),
    TM_SHIM("iphlpapi.dll", GetBestInterfaceEx),
    TM_SHIM("iphlpapi.dll", GetBestRoute),
    TM_SHIM("iphlpapi.dll", GetIpAddrTable),
    TM_SHIM("ws2_32.dll",   getnameinfo),
    { "wsock32.dll", "#5",   shim_wsock_getpeername },
    { "wsock32.dll", "#22",  shim_wsock_shutdown },
    { "wsock32.dll", "#101", shim_wsock_WSAAsyncSelect },
};

void fc3_win32_extra_register(void) {
    tm_register_shims(fc3_win32_extra_shims, sizeof fc3_win32_extra_shims / sizeof fc3_win32_extra_shims[0]);
}
