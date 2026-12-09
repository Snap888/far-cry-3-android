/*
 * ac_win32.c - the remaining Win32 entry points AssassinsCreed_Dx9.exe imports that the
 * shared runtime did not have yet (mostly ANSI variants of existing W functions).
 */
#define _GNU_SOURCE
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <arpa/inet.h>

int tm_path_to_host(const char *winpath, char *out, size_t cap);

/* ------------------------------------------------------------ kernel32: strings / locale (code page 1252 ~ Latin-1) */
static int cmp_ci(int a, int b) { return tolower(a) - tolower(b); }
static void shim_CompareStringA(void) {
    uint32_t flags = ARG(1); const uint8_t *a = G2H(ARG(2)), *b = G2H(ARG(4));
    int32_t na = (int32_t)ARG(3), nb = (int32_t)ARG(5);
    if (na < 0) na = (int32_t)strlen((const char *)a);
    if (nb < 0) nb = (int32_t)strlen((const char *)b);
    for (int32_t i = 0; i < na && i < nb; i++) {
        int d = (flags & 1) ? cmp_ci(a[i], b[i]) : (int)a[i] - (int)b[i];
        if (d) RET(d < 0 ? 1 : 3, 6);
    }
    RET(na == nb ? 2 : na < nb ? 1 : 3, 6);
}
static void shim_LCMapStringA(void) {
    uint32_t flags = ARG(1), src = ARG(2), dst = ARG(4);
    int32_t slen = (int32_t)ARG(3), dlen = (int32_t)ARG(5);
    if (slen < 0) slen = (int32_t)strlen((const char *)G2H(src)) + 1;
    if (flags & 0x400) {   /* LCMAP_SORTKEY */
        if (!dlen) RET(slen + 1, 6);
        if (dlen < slen + 1) RET(0, 6);
        for (int32_t i = 0; i < slen; i++) wr8(dst + (uint32_t)i, (uint8_t)toupper(rd8(src + (uint32_t)i)));
        wr8(dst + (uint32_t)slen, 0); RET(slen + 1, 6);
    }
    if (!dlen) RET(slen, 6);
    if (dlen < slen) RET(0, 6);
    for (int32_t i = 0; i < slen; i++) {
        uint8_t c = rd8(src + (uint32_t)i);
        if (flags & 0x100) c = (uint8_t)tolower(c);       /* LCMAP_LOWERCASE */
        else if (flags & 0x200) c = (uint8_t)toupper(c);  /* LCMAP_UPPERCASE */
        wr8(dst + (uint32_t)i, c);
    }
    RET(slen, 6);
}
static void shim_GetStringTypeA(void) {
    /* (lcid, type, src, len, out) */
    uint32_t type = ARG(1), src = ARG(2), out = ARG(4);
    int32_t len = (int32_t)ARG(3);
    if (len < 0) len = (int32_t)strlen((const char *)G2H(src)) + 1;
    for (int32_t i = 0; i < len; i++) {
        int c = rd8(src + (uint32_t)i); uint16_t t = 0;
        if (type == 1) {
            if (isupper(c)) t |= 0x1;
            if (islower(c)) t |= 0x2;
            if (isdigit(c)) t |= 0x4;
            if (isspace(c)) t |= 0x8;
            if (ispunct(c)) t |= 0x10;
            if (iscntrl(c)) t |= 0x20;
            if (c == ' ' || c == '\t') t |= 0x40;
            if (isxdigit(c)) t |= 0x80;
            if (isalpha(c) || c >= 0xC0) t |= 0x100;
        }
        wr16(out + 2u * (uint32_t)i, t);
    }
    RET(1, 5);
}
static void shim_GetConsoleOutputCP(void) { RET(437, 0); }
static void put_str(uint32_t buf, int32_t cap, const char *s, int args) {
    int32_t len = (int32_t)strlen(s) + 1;
    if (!cap) { g_eax = (uint32_t)len; g_esp += 4u + 4u * (uint32_t)args; return; }
    if (cap < len) { tm_set_last_error(122); g_eax = 0; g_esp += 4u + 4u * (uint32_t)args; return; }
    memcpy(G2H(buf), s, (size_t)len); g_eax = (uint32_t)len; g_esp += 4u + 4u * (uint32_t)args;
}
static void systime_or_now(uint32_t st, struct tm *tmv) {
    if (st) {
        memset(tmv, 0, sizeof *tmv);
        tmv->tm_year = rd16(st) - 1900; tmv->tm_mon = rd16(st + 2) - 1; tmv->tm_wday = rd16(st + 4);
        tmv->tm_mday = rd16(st + 6); tmv->tm_hour = rd16(st + 8); tmv->tm_min = rd16(st + 10); tmv->tm_sec = rd16(st + 12);
    } else { time_t t = time(NULL); localtime_r(&t, tmv); }
}
/* GetDateFormatA(lcid, flags, SYSTEMTIME*, fmt, buf, cch) */
static void shim_GetDateFormatA(void) {
    struct tm tmv; systime_or_now(ARG(2), &tmv);
    char s[64]; strftime(s, sizeof s, (ARG(1) & 2) ? "%A, %d. %B %Y" : "%d.%m.%Y", &tmv);
    put_str(ARG(4), (int32_t)ARG(5), s, 6);
}
static void shim_GetTimeFormatA(void) {
    struct tm tmv; systime_or_now(ARG(2), &tmv);
    char s[64]; strftime(s, sizeof s, (ARG(1) & 2) ? "%H:%M" : "%H:%M:%S", &tmv);
    put_str(ARG(4), (int32_t)ARG(5), s, 6);
}
/* ANSI environment block: "=C:=C:\\AssassinsCreed\0\0" style, empty apart from one entry */
static void shim_GetEnvironmentStrings(void) {
    static uint32_t block;
    if (!block) { static const char env[] = "PATH=C:\\Windows\0\0"; block = tm_galloc(sizeof env); memcpy(G2H(block), env, sizeof env); }
    RET(block, 0);
}
static void shim_FreeEnvironmentStringsA(void) { RET(1, 1); }
static void shim_FatalAppExitA(void) {
    TM_ERR("FatalAppExitA: %s", ARGS(1) ? ARGS(1) : "");
    tm_fatal("game called FatalAppExit: %s", ARGS(1) ? ARGS(1) : "");
}
/* GetComputerNameExA(format, buf, size*) */
static void shim_GetComputerNameExA(void) {
    const char *n = "ANDROID"; uint32_t sz = ARG(2), cap = sz ? rd32(sz) : 0, len = (uint32_t)strlen(n);
    if (cap <= len) { if (sz) wr32(sz, len + 1); tm_set_last_error(234); RET(0, 3); }
    memcpy(G2H(ARG(1)), n, len + 1); wr32(sz, len); RET(1, 3);
}
uint32_t tm_thread_handle_for_id(uint32_t tid);   /* thread.c */
static void shim_OpenThread(void) {
    uint32_t h = tm_thread_handle_for_id(ARG(2));
    if (!h) tm_set_last_error(87);
    RET(h, 3);
}
/* GetProcessTimes(h, creation*, exit*, kernel*, user*) */
static void shim_GetProcessTimes(void) {
    struct rusage ru; getrusage(RUSAGE_SELF, &ru);
    uint64_t user = (uint64_t)ru.ru_utime.tv_sec * 10000000ull + (uint64_t)ru.ru_utime.tv_usec * 10ull;
    uint64_t sys = (uint64_t)ru.ru_stime.tv_sec * 10000000ull + (uint64_t)ru.ru_stime.tv_usec * 10ull;
    uint64_t zero = 0;
    if (ARG(1)) memcpy(G2H(ARG(1)), &zero, 8);
    if (ARG(2)) memcpy(G2H(ARG(2)), &zero, 8);
    if (ARG(3)) memcpy(G2H(ARG(3)), &sys, 8);
    if (ARG(4)) memcpy(G2H(ARG(4)), &user, 8);
    RET(1, 5);
}
int tm_event_pulse(uint32_t h);   /* core.c */
static void shim_PulseEvent(void) { RET(tm_event_pulse(ARG(0)), 1); }
static void shim_SetThreadPriorityBoost(void) { RET(1, 2); }

/* ------------------------------------------------------------ advapi32 */
static void shim_GetUserNameA(void) {
    uint32_t buf = ARG(0), n = ARG(1);
    if (rd32(n) < 7) { wr32(n, 7); tm_set_last_error(122); RET(0, 2); }
    memcpy(G2H(buf), "Player", 7); wr32(n, 7); RET(1, 2);
}
static void shim_CryptAcquireContextA(void) { if (ARG(0)) wr32(ARG(0), 0x7800); RET(1, 5); }

/* ------------------------------------------------------------ shell32 */
static const char *csidl_path(uint32_t csidl) {
    switch (csidl & 0xFF) {
    case 0x05: return "C:\\Users\\Player\\Documents";
    case 0x1A: return "C:\\Users\\Player\\AppData\\Roaming";
    case 0x1C: return "C:\\Users\\Player\\AppData\\Local";
    case 0x23: return "C:\\ProgramData";
    case 0x2E: return "C:\\Users\\Public\\Documents";
    case 0x28: return "C:\\Users\\Player";
    case 0x10: return "C:\\Users\\Player\\Desktop";
    case 0x24: return "C:\\Windows";
    case 0x25: return "C:\\Windows\\System32";
    case 0x26: return "C:\\Program Files";
    default: return NULL;
    }
}
static void mkdir_win(const char *p) {
    char host[2048]; tm_path_to_host(p, host, sizeof host);
    char cmd[2100]; snprintf(cmd, sizeof cmd, "%s", host);
    for (char *c = cmd + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(cmd, 0755); *c = '/'; }
    mkdir(cmd, 0755);
}
/* SHGetSpecialFolderPathA(hwnd, path, csidl, create) */
static void shim_SHGetSpecialFolderPathA(void) {
    const char *p = csidl_path(ARG(2));
    if (!p) { TM_WARN("SHGetSpecialFolderPathA csidl %X unknown", ARG(2)); RET(0, 4); }
    snprintf((char *)G2H(ARG(1)), 260, "%s", p);
    if (ARG(3)) mkdir_win(p);
    TM_INFO("SHGetSpecialFolderPathA(%X) = %s", ARG(2), p);
    RET(1, 4);
}
/* SHCreateDirectoryExA(hwnd, path, sa) */
static void shim_SHCreateDirectoryExA(void) { if (ARGS(1)) mkdir_win(ARGS(1)); RET(0, 3); }

/* ------------------------------------------------------------ ws2_32 */
static void shim_WSAAsyncSelect(void) { RET(0, 4); }
static void shim_ntohl(void) { RET(ntohl(ARG(0)), 1); }
static void shim_gethostbyaddr(void) { tm_set_last_error(11004); RET(0, 3); }

/* ------------------------------------------------------------ wininet: no browser cookies */
static void shim_InternetGetCookieW(void) { tm_set_last_error(12006); RET(0, 4); }
static void shim_InternetSetCookieW(void) { RET(1, 3); }

/* ------------------------------------------------------------ winmm */
/* waveOutGetDevCapsA(id, WAVEOUTCAPSA*, size): one stereo 16-bit output */
static void shim_waveOutGetDevCapsA(void) {
    uint32_t p = ARG(1);
    if (!p || ARG(2) < 52) RET(11, 3);
    memset(G2H(p), 0, ARG(2));
    wr16(p, 1); wr16(p + 2, 1); wr32(p + 4, 0x0100);
    snprintf((char *)G2H(p + 8), 32, "Android Audio");
    wr32(p + 40, 0xFFF); wr16(p + 44, 2); wr32(p + 48, 0x2C);
    RET(0, 3);
}


/* ------------------------------------------------------------ binkw32.dll's remaining imports */
static void shim_GetWindowsDirectoryA(void) {
    const char *s = "C:\\Windows"; uint32_t n = (uint32_t)strlen(s);
    if (ARG(1) <= n) RET(n + 1, 2);
    memcpy(G2H(ARG(0)), s, n + 1); RET(n, 2);
}
static void shim_GetSystemDirectoryA(void) {
    const char *s = "C:\\Windows\\System32"; uint32_t n = (uint32_t)strlen(s);
    if (ARG(1) <= n) RET(n + 1, 2);
    memcpy(G2H(ARG(0)), s, n + 1); RET(n, 2);
}
/* GDI: Bink's BinkBuffer blitter (not used by the game, which copies frames into D3D textures) */
static void shim_GetDeviceCaps(void) {
    switch (ARG(1)) { case 12: RET(32, 2); case 14: RET(1, 2); case 8: RET(1920, 2); case 10: RET(1080, 2); case 116: RET(60, 2); default: RET(0, 2); }
}
static void shim_CreateCompatibleDC(void) { RET(0x7761, 1); }
static void shim_CreateCompatibleBitmap(void) { RET(0, 3); }
static void shim_CreateDIBSection(void) { if (ARG(3)) wr32(ARG(3), 0); RET(0, 6); }
static void shim_SelectObject(void) { RET(0, 2); }
static void shim_DeleteObject(void) { RET(1, 1); }
static void shim_SetStretchBltMode(void) { RET(1, 2); }
static void shim_StretchBlt(void) { RET(1, 11); }
static void shim_SetPixel(void) { RET(0, 4); }
static void shim_GetPixel(void) { RET(0, 3); }
/* waveOut: Bink's own sound output; the game routes Bink audio through DirectSound instead */
static void shim_waveOutOpen(void) { if (ARG(0)) wr32(ARG(0), 0); RET(6, 6); }   /* MMSYSERR_NODRIVER */
static void shim_waveOutClose(void) { RET(0, 1); }
static void shim_waveOutPrepareHeader(void) { RET(0, 3); }
static void shim_waveOutUnprepareHeader(void) { RET(0, 3); }
static void shim_waveOutWrite(void) { RET(0, 3); }
static void shim_waveOutReset(void) { RET(0, 1); }
static void shim_waveOutPause(void) { RET(0, 1); }
static void shim_waveOutRestart(void) { RET(0, 1); }
static void shim_waveOutSetVolume(void) { RET(0, 2); }

static const tm_shim_def ac_win32_shims[] = {
#define K(n) TM_SHIM("kernel32.dll", n)
    K(CompareStringA), K(LCMapStringA), K(GetStringTypeA), K(GetConsoleOutputCP), K(GetDateFormatA), K(GetTimeFormatA),
    K(GetEnvironmentStrings), K(FreeEnvironmentStringsA), K(FatalAppExitA), K(GetComputerNameExA), K(OpenThread),
    K(GetProcessTimes), K(PulseEvent), K(SetThreadPriorityBoost),
#undef K
    TM_SHIM("advapi32.dll", GetUserNameA), TM_SHIM("advapi32.dll", CryptAcquireContextA),
    TM_SHIM("shell32.dll", SHGetSpecialFolderPathA), TM_SHIM("shell32.dll", SHCreateDirectoryExA),
    TM_SHIM("ws2_32.dll", WSAAsyncSelect), TM_SHIM("ws2_32.dll", ntohl), TM_SHIM("ws2_32.dll", gethostbyaddr),
    TM_SHIM("wininet.dll", InternetGetCookieW), TM_SHIM("wininet.dll", InternetSetCookieW),
    TM_SHIM("winmm.dll", waveOutGetDevCapsA),
    TM_SHIM("kernel32.dll", GetWindowsDirectoryA), TM_SHIM("kernel32.dll", GetSystemDirectoryA),
#define G(n) TM_SHIM("gdi32.dll", n)
    G(GetDeviceCaps), G(CreateCompatibleDC), G(CreateCompatibleBitmap), G(CreateDIBSection), G(SelectObject),
    G(DeleteObject), G(SetStretchBltMode), G(StretchBlt), G(SetPixel), G(GetPixel),
#undef G
#define W(n) TM_SHIM("winmm.dll", n)
    W(waveOutOpen), W(waveOutClose), W(waveOutPrepareHeader), W(waveOutUnprepareHeader), W(waveOutWrite),
    W(waveOutReset), W(waveOutPause), W(waveOutRestart), W(waveOutSetVolume),
#undef W
};
void ac_win32_register(void) { tm_register_shims(ac_win32_shims, sizeof ac_win32_shims / sizeof ac_win32_shims[0]); }
