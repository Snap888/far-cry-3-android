/*
 * fc2_win32.c - Additional Win32, CryptoAPI, WinHTTP, Secur32, Crypt32, DbgHelp,
 * GDI+, OLEAUT32, PSAPI, WS2_32, User32, Shell32, Kernel32 shims for Far Cry 2.
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include "tmcom.h"

/* ---------------------------------------------------------------- Kernel32 */
static void shim_lstrlenA(void) { const char *s = ARGS(0); RET(s ? (uint32_t)strlen(s) : 0, 1); }
static void shim_lstrlenW(void) { uint32_t p = ARG(0); RET(p ? (uint32_t)tm_wcslen(p) : 0, 1); }
extern uint32_t tm_current_lcid(void);
static void shim_GetThreadLocale(void) { RET(tm_current_lcid(), 0); }
static void shim_HeapSetInformation(void) { RET(1, 4); }
static void shim_SetEnvironmentVariableW(void) { RET(1, 2); }
static void shim_GetEnvironmentVariableW(void) { tm_set_last_error(203); RET(0, 3); }
static void shim_DeviceIoControl(void) { RET(0, 8); }
static void shim_GetNamedPipeHandleStateA(void) { RET(0, 7); }
static void shim_ReadDirectoryChangesW(void) { RET(0, 8); }
static void shim_OpenMutexA(void) { tm_set_last_error(2); RET(0, 3); }
static void shim_GetSystemPowerStatus(void) {
    uint32_t p = ARG(0);
    if (p) {
        memset(G2H(p), 0, 12);
        wr8(p + 0, 1);    /* ACLineStatus = online */
        wr8(p + 1, 0);    /* BatteryFlag */
        wr8(p + 2, 100);  /* BatteryLifePercent */
        wr32(p + 4, 0xFFFFFFFFu);
        wr32(p + 8, 0xFFFFFFFFu);
    }
    RET(1, 1);
}
static void shim_GetDiskFreeSpaceExA(void) {
    uint64_t avail = 16ull << 30, total = 64ull << 30, freeb = 16ull << 30;
    if (ARG(1)) memcpy(G2H(ARG(1)), &avail, 8);
    if (ARG(2)) memcpy(G2H(ARG(2)), &total, 8);
    if (ARG(3)) memcpy(G2H(ARG(3)), &freeb, 8);
    RET(1, 4);
}
static void shim_GetVersionExW(void) {
    uint32_t p = ARG(0);
    if (p) {
        uint32_t sz = rd32(p);
        memset(G2H(p), 0, sz > 276 ? 276 : sz);
        wr32(p + 0, sz); wr32(p + 4, 6); wr32(p + 8, 1); wr32(p + 12, 7601); wr32(p + 16, 2);
    }
    RET(1, 1);
}
static void shim_IsWow64Process(void) { if (ARG(1)) wr32(ARG(1), 0); RET(1, 2); }
static void shim_SetThreadPriorityBoost(void) { RET(1, 2); }
static void shim_GetProcessAffinityMask(void) { if (ARG(1)) wr32(ARG(1), 0xF); if (ARG(2)) wr32(ARG(2), 0xF); RET(1, 3); }
static void shim_GetConsoleMode(void) { if (ARG(1)) wr32(ARG(1), 0); RET(0, 2); }
static void shim_WriteConsoleA(void) { if (ARG(3)) wr32(ARG(3), ARG(2)); RET(1, 5); }
static void shim_WriteConsoleW(void) { if (ARG(3)) wr32(ARG(3), ARG(2)); RET(1, 5); }
static void shim_GetConsoleCP(void) { RET(65001, 0); }
static void shim_GetConsoleOutputCP(void) { RET(65001, 0); }
static void shim_GetStringTypeA(void) { RET(0, 5); }
uint32_t tm_user32_register_class_w(uint32_t c);
static void shim_RegisterClassW(void) { RET(tm_user32_register_class_w(ARG(0)), 1); }
static void shim_UnregisterClassW(void) { RET(1, 2); }
static void shim_LoadStringA(void) { if (ARG(2) && ARG(3)) wr8(ARG(2), 0); RET(0, 4); }
static void shim_ChoosePixelFormat(void) { RET(1, 2); }
static void shim_SetPixelFormat(void) { RET(1, 3); }

/* Gear SystemDetection's bundled probe imports only the small WGL subset below.
 * It creates a hidden window, asks for GL_VENDOR/GL_RENDERER/GL_VERSION, and
 * tears the context down; the game itself renders through D3D9/DXVK, not OpenGL.
 * A non-null probe context avoids falsely reporting "no adapter" on Android. */
static void shim_wglCreateContext(void) { RET(0x7762u, 1); }
static void shim_wglDeleteContext(void) { RET(1, 1); }
static void shim_wglMakeCurrent(void) { RET(1, 2); }
static void shim_glGetString(void) {
    static uint32_t vendor, renderer, version, extensions;
    uint32_t value = 0;
    switch (ARG(0)) {
        case 0x1F00: if (!vendor) vendor = tm_gstrdup("Qualcomm"); value = vendor; break; /* GL_VENDOR */
        case 0x1F01: if (!renderer) renderer = tm_gstrdup("Adreno 740"); value = renderer; break; /* GL_RENDERER */
        case 0x1F02: if (!version) version = tm_gstrdup("3.0"); value = version; break; /* GL_VERSION */
        case 0x1F03: if (!extensions) extensions = tm_gstrdup(""); value = extensions; break; /* GL_EXTENSIONS */
        default: break;
    }
    RET(value, 1);
}
static void shim_CoInitializeSecurity(void) { RET(0, 9); }
static void shim_CoSetProxyBlanket(void) { RET(0, 8); }
static void shim_CryptAcquireContextW(void) { if (ARG(0)) wr32(ARG(0), 0x62000001u); RET(1, 5); }
static void shim_CryptGenKey(void) { if (ARG(3)) wr32(ARG(3), 0x62000002u); RET(1, 4); }
static void shim_CryptDestroyKey(void) { RET(1, 1); }
static void shim_CryptEncrypt(void) { RET(1, 7); }
static void shim_CryptDecrypt(void) { RET(1, 6); }
static void shim_GetPrivateProfileStringW(void) {
    char sec[128], key[128], def[256], path[1024];
    tm_w2u(ARG(0), sec, sizeof sec);
    tm_w2u(ARG(1), key, sizeof key);
    tm_w2u(ARG(2), def, sizeof def);
    uint32_t out_va = ARG(3), cap = ARG(4);
    tm_w2u(ARG(5), path, sizeof path);
    char host[2048]; tm_path_to_host(path, host, sizeof host);
    char result[512]; snprintf(result, sizeof result, "%s", def);
    FILE *f = fopen(host, "rb");
    if (f) {
        char line[512]; int in_sec = 0;
        while (fgets(line, sizeof line, f)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            size_t l = strlen(p);
            while (l > 0 && (p[l-1] == '\r' || p[l-1] == '\n' || p[l-1] == ' ' || p[l-1] == '\t')) p[--l] = 0;
            if (!*p || *p == ';' || *p == '#') continue;
            if (*p == '[') {
                char *e = strchr(p + 1, ']');
                if (e) { *e = 0; in_sec = !strcasecmp(p + 1, sec); }
            } else if (in_sec) {
                char *eq = strchr(p, '=');
                if (eq) {
                    *eq = 0;
                    char *k = p; size_t kl = strlen(k);
                    while (kl > 0 && (k[kl-1] == ' ' || k[kl-1] == '\t')) k[--kl] = 0;
                    if (!strcasecmp(k, key)) {
                        char *v = eq + 1;
                        while (*v == ' ' || *v == '\t') v++;
                        snprintf(result, sizeof result, "%s", v);
                        break;
                    }
                }
            }
        }
        fclose(f);
    }
    int w = (out_va && cap) ? tm_u2w(result, out_va, (int)cap) : 0;
    RET((uint32_t)w, 6);
}

/* ---------------------------------------------------------------- User32 / GDI32 / Shell32 / PSAPI */
static void shim_AdjustWindowRectEx(void) { RET(1, 4); }
static void shim_MoveWindow(void) { RET(1, 6); }
static void shim_SetWindowTextA(void) { RET(1, 2); }
static void shim_PostMessageA(void) { RET(1, 4); }
static void shim_UpdateLayeredWindow(void) { RET(1, 9); }
static void shim_GetKeyboardLayout(void) { RET(0x04090409u, 1); }
static void shim_IsCharAlphaNumericW(void) { uint16_t c = (uint16_t)ARG(0); RET(c < 128 ? (uint32_t)isalnum(c) : 1u, 1); }
static void shim_MapVirtualKeyExA(void) { RET(ARG(0), 3); }
static void shim_ToAsciiEx(void) {
    uint32_t vk = ARG(0), out = ARG(3);
    if (vk >= 0x20 && vk <= 0x7E && out) { wr16(out, (uint16_t)vk); RET(1, 6); }
    RET(0, 6);
}
static void shim_EnumDisplaySettingsA(void) {
    uint32_t mode = ARG(1), dm = ARG(2);
    if (!dm) RET(0, 3);
    int w = 1280, h = 720;
    if (g_platform.get_display_size) g_platform.get_display_size(&w, &h);
    static const int modes[][2] = { {1280, 720}, {1920, 1080}, {1024, 768}, {800, 600} };
    int mw = w, mh = h;
    if (mode != 0xFFFFFFFFu && mode != 0xFFFFFFFEu) {
        if (mode == 0) { mw = w; mh = h; }
        else if (mode <= 4) { mw = modes[mode - 1][0]; mh = modes[mode - 1][1]; }
        else RET(0, 3);
    }
    wr16(dm + 36, 156);      /* dmSize = sizeof(DEVMODEA) */
    wr32(dm + 40, 0x005C0000u); /* DM_BITSPERPEL|DM_PELSWIDTH|DM_PELSHEIGHT|DM_DISPLAYFREQUENCY */
    wr32(dm + 104, 32);      /* dmBitsPerPel */
    wr32(dm + 108, (uint32_t)mw);
    wr32(dm + 112, (uint32_t)mh);
    wr32(dm + 120, 60);      /* dmDisplayFrequency */
    RET(1, 3);
}
/* wsprintfA is __cdecl! */
static int fc2_wsprintf_impl(char *out, size_t cap, const char *fmt, uint32_t va) {
    size_t pos = 0;
    #define EM(c) do { char _ch = (c); if (pos + 1 < cap) out[pos] = _ch; pos++; } while (0)
    while (*fmt) {
        if (*fmt != '%') { EM(*fmt++); continue; }
        fmt++;
        if (*fmt == '%') { EM('%'); fmt++; continue; }
        char spec[64]; size_t sp = 0; spec[sp++] = '%';
        while (*fmt && strchr("-+ #0123456789.", *fmt) && sp < 50) spec[sp++] = *fmt++;
        int is_l = 0;
        if (*fmt == 'l') { is_l = 1; fmt++; } else if (*fmt == 'h') { fmt++; }
        char c = *fmt ? *fmt++ : 0;
        char tmp[512]; int n = 0;
        if (c == 's' || c == 'S') {
            uint32_t p = rd32(va); va += 4;
            char wb[512];
            const char *s = !p ? "(null)" : ((c == 'S' || is_l) ? tm_w2u(p, wb, sizeof wb) : (const char *)G2H(p));
            spec[sp++] = 's'; spec[sp] = 0; n = snprintf(tmp, sizeof tmp, spec, s);
        } else if (c == 'c' || c == 'C') {
            int ch = (int)rd32(va); va += 4;
            spec[sp++] = 'c'; spec[sp] = 0; n = snprintf(tmp, sizeof tmp, spec, ch & 0xFF);
        } else if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X') {
            uint32_t v = rd32(va); va += 4;
            spec[sp++] = c; spec[sp] = 0;
            n = (c == 'd' || c == 'i') ? snprintf(tmp, sizeof tmp, spec, (int32_t)v) : snprintf(tmp, sizeof tmp, spec, v);
        } else if (c == 'p') {
            n = snprintf(tmp, sizeof tmp, "%08X", rd32(va)); va += 4;
        }
        for (int i = 0; i < n && i < (int)sizeof tmp; i++) EM(tmp[i]);
    }
    if (cap) out[pos < cap ? pos : cap - 1] = 0;
    #undef EM
    return (int)pos;
}
static void shim_wsprintfA(void) {
    RETC((uint32_t)fc2_wsprintf_impl(G2H(ARG(0)), 1024, ARGS(1), g_esp + 12));
}

static void shim_CreateSolidBrush(void) { RET(0x55550001u, 1); }
static void shim_GetStockObject(void)   { RET(0x55550002u, 1); }

static void shim_SHGetFolderPathA(void) {
    uint32_t csidl = ARG(1) & 0xFFu, out = ARG(4);
    const char *p = "C:\\Users\\Player\\Documents";
    if (csidl == 0x1A || csidl == 0x1C) p = "C:\\Users\\Player\\AppData\\Roaming";
    else if (csidl == 0x23) p = "C:\\ProgramData";
    else if (csidl == 0x05) p = "C:\\Users\\Player\\Documents";
    if (out) {
        strcpy((char *)G2H(out), p);
        char host[2048]; tm_path_to_host(p, host, sizeof host);
        char tmp[2048]; snprintf(tmp, sizeof tmp, "%s", host);
        for (char *q = tmp + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(tmp, 0755); *q = '/'; }
        mkdir(tmp, 0755);
    }
    RET(0, 5); /* S_OK */
}

static void shim_GetPerformanceInfo(void) {
    uint32_t pi = ARG(0), cb = ARG(1);
    if (!pi || cb < 56) RET(0, 2);
    memset(G2H(pi), 0, cb);
    wr32(pi + 0, cb);
    wr32(pi + 4, 32768);   /* CommitTotal (pages) */
    wr32(pi + 8, 524288);  /* CommitLimit (2 GB) */
    wr32(pi + 12, 32768);  /* CommitPeak */
    wr32(pi + 16, 524288); /* PhysicalTotal (2 GB) */
    wr32(pi + 20, 393216); /* PhysicalAvailable (1.5 GB) */
    wr32(pi + 24, 65536);  /* SystemCache */
    wr32(pi + 40, 4096);   /* PageSize */
    wr32(pi + 44, 256);    /* HandleCount */
    wr32(pi + 48, 32);     /* ProcessCount */
    wr32(pi + 52, 128);    /* ThreadCount */
    RET(1, 2);
}

/* ---------------------------------------------------------------- Advapi32 (Registry write + CryptoAPI hash) */
static void shim_RegCreateKeyExA(void) {
    if (ARG(7)) wr32(ARG(7), 0x60000001u);
    if (ARG(8)) wr32(ARG(8), 1); /* REG_CREATED_NEW_KEY */
    RET(0, 9);
}
static void shim_RegSetValueExA(void) { RET(0, 6); }

/* Minimal SHA-1 / MD5 / hash stub for CryptoAPI */
typedef struct { uint8_t buf[64]; uint32_t len; uint32_t alg; uint32_t h[5]; } fc2_hash;
static fc2_hash g_hashes[32];
static void shim_CryptCreateHash(void) {
    uint32_t alg = ARG(1), out = ARG(4);
    for (int i = 1; i < 32; i++) {
        if (!g_hashes[i].alg) {
            memset(&g_hashes[i], 0, sizeof g_hashes[i]);
            g_hashes[i].alg = alg ? alg : 0x8003u;
            g_hashes[i].h[0] = 0x67452301u; g_hashes[i].h[1] = 0xEFCDAB89u;
            g_hashes[i].h[2] = 0x98BADCFEu; g_hashes[i].h[3] = 0x10325476u; g_hashes[i].h[4] = 0xC3D2E1F0u;
            if (out) wr32(out, (uint32_t)(0x61000000u + i));
            RET(1, 5);
        }
    }
    RET(0, 5);
}
static void shim_CryptHashData(void) {
    uint32_t idx = ARG(0) - 0x61000000u, data = ARG(1), len = ARG(2);
    if (idx >= 1 && idx < 32 && data) {
        const uint8_t *p = G2H(data);
        for (uint32_t i = 0; i < len; i++) {
            g_hashes[idx].h[i % 5] = g_hashes[idx].h[i % 5] * 16777619u ^ p[i];
        }
        g_hashes[idx].len += len;
    }
    RET(1, 4);
}
static void shim_CryptGetHashParam(void) {
    uint32_t idx = ARG(0) - 0x61000000u, param = ARG(1), data = ARG(2), plen = ARG(3);
    if (idx < 1 || idx >= 32) RET(0, 5);
    uint32_t dlen = (g_hashes[idx].alg == 0x8004u) ? 20 : 16; /* SHA1=20, MD5=16 */
    if (param == 4) { /* HP_HASHSIZE */
        if (data) wr32(data, dlen);
        if (plen) wr32(plen, 4);
        RET(1, 5);
    }
    if (param == 2) { /* HP_HASHVAL */
        if (data) memcpy(G2H(data), g_hashes[idx].h, dlen);
        if (plen) wr32(plen, dlen);
        RET(1, 5);
    }
    RET(0, 5);
}
static void shim_CryptDestroyHash(void) {
    uint32_t idx = ARG(0) - 0x61000000u;
    if (idx >= 1 && idx < 32) g_hashes[idx].alg = 0;
    RET(1, 1);
}

/* ---------------------------------------------------------------- OLEAUT32 / OLE32 */
static void shim_SysAllocString(void) {
    uint32_t wva = ARG(0);
    if (!wva) RET(0, 1);
    size_t n = tm_wcslen(wva);
    uint32_t blk = tm_galloc((uint32_t)(4 + (n + 1) * 2));
    wr32(blk, (uint32_t)(n * 2));
    memcpy(G2H(blk + 4), G2H(wva), (n + 1) * 2);
    RET(blk + 4, 1);
}
static void shim_SysFreeString(void) { uint32_t p = ARG(0); if (p) tm_gfree(p - 4); RET(0, 1); }
static void shim_VariantInit(void)   { if (ARG(0)) memset(G2H(ARG(0)), 0, 16); RET(0, 1); }
static void shim_VariantClear(void)  { if (ARG(0)) memset(G2H(ARG(0)), 0, 16); RET(0, 1); }
static void is_qi(void) { if (ARG(2)) wr32(ARG(2), 0); RET(E_NOINTERFACE, 3); }
static void is_addref(void) { RET(tm_com_addref(ARG(0)), 1); }
static void is_release(void) { RET(tm_com_release(ARG(0), NULL), 1); }
static void is_noop2(void) { RET(0x80004001u, 2); }
static void is_noop3(void) { RET(0x80004001u, 3); }
static void is_noop4(void) { RET(0x80004001u, 4); }
static tm_shim_fn istream_methods[] = {
    is_qi, is_addref, is_release,
    is_noop4, is_noop4, is_noop4, is_noop3, is_noop4, is_noop2, is_noop2, is_noop3, is_noop3, is_noop3, is_noop2
};
static tm_com_class c_istream = { "IStream", 14, istream_methods, NULL, 0xFC01, 0, 0 };
static void shim_CreateStreamOnHGlobal(void) {
    if (!c_istream.vtable) tm_com_class_init(&c_istream);
    uint32_t obj = tm_com_new(&c_istream, (void *)(uintptr_t)ARG(0));
    if (ARG(2)) wr32(ARG(2), obj);
    RET(0 /* S_OK */, 3);
}

/* ---------------------------------------------------------------- WS2_32 / WSOCK32 */
static void shim_ntohl(void) { RET(ntohl(ARG(0)), 1); }
static void shim_gethostbyaddr(void) { RET(0, 3); }
static void shim_WSAAsyncSelect(void) { RET(0, 4); }
static void shim_WSASetLastError_wsock(void) { RET(0, 1); }
static void shim_WSAAddressToStringA(void) {
    uint32_t sa = ARG(0), out = ARG(3), plen = ARG(4);
    char s[64] = "127.0.0.1";
    if (sa) {
        uint8_t *b = G2H(sa + 4);
        snprintf(s, sizeof s, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    }
    uint32_t need = (uint32_t)strlen(s) + 1;
    if (out && plen && rd32(plen) >= need) { strcpy((char *)G2H(out), s); wr32(plen, need); RET(0, 5); }
    if (plen) wr32(plen, need);
    RET(0xFFFFFFFFu, 5);
}

/* ---------------------------------------------------------------- Offline / Splash / Crash Reporter Stubs */
/* GDI+ (only used for splash bitmap; failing GdiplusStartup cleanly skips splash!) */
static void shim_GdiplusStartup(void)  { if (ARG(0)) wr32(ARG(0), 1); RET(0, 3); }
static void shim_GdiplusShutdown(void) { RET(0, 1); }
static void shim_GdipAlloc(void)       { RET(tm_galloc(ARG(0) ? ARG(0) : 1), 1); }
static void shim_GdipFree(void)        { if (ARG(0)) tm_gfree(ARG(0)); RET(0, 1); }
static void shim_GdipCreateBitmapFromStream(void) { if (ARG(1)) wr32(ARG(1), 0); RET(1 /* GenericError */, 2); }
static void shim_GdipCreateHBITMAPFromBitmap(void) { if (ARG(1)) wr32(ARG(1), 0); RET(1, 3); }
static void shim_GdipCloneImage(void)  { if (ARG(1)) wr32(ARG(1), 0); RET(1, 2); }
static void shim_GdipDisposeImage(void){ RET(0, 1); }

/* DbgHelp (crash dump / stack trace) */
static void shim_SymInitialize(void) { RET(0, 3); }
static void shim_SymCleanup(void)    { RET(1, 1); }
static void shim_SymGetOptions(void) { RET(0, 0); }
static void shim_SymSetOptions(void) { RET(ARG(0), 1); }
static void shim_SymSetSearchPath(void) { RET(0, 2); }
static void shim_SymLoadModule(void) { RET(0, 6); }
static void shim_SymUnloadModule(void) { RET(1, 2); }
static void shim_SymGetModuleInfo(void) { RET(0, 3); }
static void shim_SymGetSymFromAddr(void) { RET(0, 4); }
static void shim_SymGetLineFromAddr(void) { RET(0, 4); }
static void shim_SymFindFileInPath(void) { RET(0, 10); }
static void shim_EnumerateLoadedModules(void) { RET(0, 3); }
static void shim_EnumerateLoadedModules64(void) { RET(0, 3); }

/* WinHTTP (online features — offline fail cleanly) */
static void shim_WinHttpOpen(void) { RET(0, 5); }
static void shim_WinHttpCloseHandle(void) { RET(1, 1); }
static void shim_WinHttpConnect(void) { RET(0, 4); }
static void shim_WinHttpOpenRequest(void) { RET(0, 7); }
static void shim_WinHttpSendRequest(void) { RET(0, 7); }
static void shim_WinHttpReceiveResponse(void) { RET(0, 2); }
static void shim_WinHttpQueryHeaders(void) { RET(0, 6); }
static void shim_WinHttpQueryDataAvailable(void) { RET(0, 2); }
static void shim_WinHttpReadData(void) { RET(0, 4); }
static void shim_WinHttpWriteData(void) { RET(0, 4); }
static void shim_WinHttpAddRequestHeaders(void) { RET(0, 4); }
static void shim_WinHttpSetOption(void) { RET(0, 4); }
static void shim_WinHttpSetStatusCallback(void) { RET(0, 4); }
static void shim_WinHttpSetTimeouts(void) { RET(0, 5); }
static void shim_WinHttpCrackUrl(void) { RET(0, 4); }
static void shim_WinHttpGetDefaultProxyConfiguration(void) { RET(0, 1); }
static void shim_WinHttpGetIEProxyConfigForCurrentUser(void) { RET(0, 1); }

/* Secur32 / Crypt32 (TLS for online servers — offline fail cleanly) */
static void shim_AcquireCredentialsHandleA(void) { RET(0x8009030Eu, 9); }
static void shim_InitializeSecurityContextA(void) { RET(0x8009030Eu, 12); }
static void shim_FreeCredentialsHandle(void) { RET(0, 1); }
static void shim_DeleteSecurityContext(void) { RET(0, 1); }
static void shim_FreeContextBuffer(void) { RET(0, 1); }
static void shim_QueryContextAttributesA(void) { RET(0x80090302u, 3); }
static void shim_EncryptMessage(void) { RET(0x80090302u, 4); }
static void shim_DecryptMessage(void) { RET(0x80090302u, 4); }
static void shim_ApplyControlToken(void) { RET(0, 2); }
static void shim_CertGetCertificateChain(void) { RET(0, 8); }
static void shim_CertVerifyCertificateChainPolicy(void) { RET(0, 4); }
static void shim_CertFreeCertificateChain(void) { RET(0, 1); }
static void shim_CertFreeCertificateContext(void) { RET(1, 1); }

static const tm_shim_def fc2_win32_shims[] = {
#define K(n) TM_SHIM("kernel32.dll", n)
    K(lstrlenA), K(lstrlenW), K(GetThreadLocale), K(HeapSetInformation),
    K(SetEnvironmentVariableW), K(GetEnvironmentVariableW), K(DeviceIoControl), K(GetNamedPipeHandleStateA),
    K(ReadDirectoryChangesW), K(OpenMutexA), K(GetSystemPowerStatus),
    K(GetDiskFreeSpaceExA), K(GetPrivateProfileStringW),
    K(GetVersionExW), K(IsWow64Process), K(SetThreadPriorityBoost), K(GetProcessAffinityMask),
    K(GetConsoleMode), K(WriteConsoleA), K(WriteConsoleW), K(GetConsoleCP), K(GetConsoleOutputCP), K(GetStringTypeA),
#undef K
#define U(n) TM_SHIM("user32.dll", n)
    U(AdjustWindowRectEx), U(MoveWindow), U(SetWindowTextA), U(PostMessageA),
    U(UpdateLayeredWindow), U(GetKeyboardLayout), U(IsCharAlphaNumericW),
    U(MapVirtualKeyExA), U(ToAsciiEx), U(EnumDisplaySettingsA), U(wsprintfA),
    U(RegisterClassW), U(UnregisterClassW), U(LoadStringA),
#undef U
    TM_SHIM("gdi32.dll", CreateSolidBrush), TM_SHIM("gdi32.dll", GetStockObject),
    TM_SHIM("gdi32.dll", ChoosePixelFormat), TM_SHIM("gdi32.dll", SetPixelFormat),
    TM_SHIM("opengl32.dll", wglCreateContext), TM_SHIM("opengl32.dll", wglDeleteContext),
    TM_SHIM("opengl32.dll", wglMakeCurrent), TM_SHIM("opengl32.dll", glGetString),
    TM_SHIM("shell32.dll", SHGetFolderPathA),
    TM_SHIM("psapi.dll", GetPerformanceInfo),
    TM_SHIM("ole32.dll", CreateStreamOnHGlobal),
    TM_SHIM("ole32.dll", CoInitializeSecurity), TM_SHIM("ole32.dll", CoSetProxyBlanket),
    { "oleaut32.dll", "#2", shim_SysAllocString },
    { "oleaut32.dll", "#6", shim_SysFreeString },
    { "oleaut32.dll", "#8", shim_VariantInit },
    { "oleaut32.dll", "#9", shim_VariantClear },
    TM_SHIM("advapi32.dll", RegCreateKeyExA), TM_SHIM("advapi32.dll", RegSetValueExA),
    TM_SHIM("advapi32.dll", CryptCreateHash), TM_SHIM("advapi32.dll", CryptHashData),
    TM_SHIM("advapi32.dll", CryptGetHashParam), TM_SHIM("advapi32.dll", CryptDestroyHash),
    TM_SHIM("advapi32.dll", CryptAcquireContextW), TM_SHIM("advapi32.dll", CryptGenKey),
    TM_SHIM("advapi32.dll", CryptDestroyKey), TM_SHIM("advapi32.dll", CryptEncrypt),
    TM_SHIM("advapi32.dll", CryptDecrypt),
    { "ws2_32.dll", "#14", shim_ntohl },
    { "ws2_32.dll", "#51", shim_gethostbyaddr },
    { "ws2_32.dll", "#101", shim_WSAAsyncSelect },
    TM_SHIM("ws2_32.dll", WSAAddressToStringA),
    { "wsock32.dll", "#112", shim_WSASetLastError_wsock },
#define G(n) TM_SHIM("gdiplus.dll", n)
    G(GdiplusStartup), G(GdiplusShutdown), G(GdipAlloc), G(GdipFree),
    G(GdipCreateBitmapFromStream),
    { "gdiplus.dll", "GdipCreateBitmapFromStreamICM", shim_GdipCreateBitmapFromStream },
    G(GdipCreateHBITMAPFromBitmap),
    G(GdipCloneImage), G(GdipDisposeImage),
#undef G
#define D(n) TM_SHIM("dbghelp.dll", n)
    D(SymInitialize), D(SymCleanup), D(SymGetOptions), D(SymSetOptions),
    D(SymSetSearchPath), D(SymLoadModule), D(SymUnloadModule),
    D(SymGetModuleInfo), D(SymGetSymFromAddr), D(SymGetLineFromAddr), D(SymFindFileInPath),
    D(EnumerateLoadedModules), D(EnumerateLoadedModules64),
#undef D
#define H(n) TM_SHIM("winhttp.dll", n)
    H(WinHttpOpen), H(WinHttpCloseHandle), H(WinHttpConnect), H(WinHttpOpenRequest),
    H(WinHttpSendRequest), H(WinHttpReceiveResponse), H(WinHttpQueryHeaders),
    H(WinHttpQueryDataAvailable), H(WinHttpReadData), H(WinHttpWriteData),
    H(WinHttpAddRequestHeaders), H(WinHttpSetOption), H(WinHttpSetStatusCallback),
    H(WinHttpSetTimeouts), H(WinHttpCrackUrl), H(WinHttpGetDefaultProxyConfiguration),
    H(WinHttpGetIEProxyConfigForCurrentUser),
#undef H
#define S(n) TM_SHIM("secur32.dll", n)
    S(AcquireCredentialsHandleA), S(InitializeSecurityContextA),
    S(FreeCredentialsHandle), S(DeleteSecurityContext), S(FreeContextBuffer),
    S(QueryContextAttributesA), S(EncryptMessage), S(DecryptMessage), S(ApplyControlToken),
#undef S
#define R(n) TM_SHIM("crypt32.dll", n)
    R(CertGetCertificateChain), R(CertVerifyCertificateChainPolicy),
    R(CertFreeCertificateChain), R(CertFreeCertificateContext),
#undef R
};

void fc2_win32_register(void) {
    tm_register_shims(fc2_win32_shims, sizeof fc2_win32_shims / sizeof fc2_win32_shims[0]);
}
