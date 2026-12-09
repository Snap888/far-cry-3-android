/* Desktop debug host: runs the lifted game on Linux x86-64 (Xvfb + lavapipe in the container).
 * usage: achost <game folder>/AssassinsCreed_Dx9.exe [user_dir] */
#include "tmrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

static void on_sig(int sig, siginfo_t *si, void *uc) {
    (void)uc; uintptr_t a = (uintptr_t)si->si_addr, b = (uintptr_t)g_mem_base;
    char m[128];
    if (a >= b && a < b + 0x100000000ull) snprintf(m, sizeof m, "signal %d at guest %08X in func %08X", sig, (unsigned)(a - b), g_cur_func);
    else snprintf(m, sizeof m, "signal %d at host %p in func %08X", sig, si->si_addr, g_cur_func);
    tm_dump_state(m); fflush(stderr); _exit(139);
}
void *dxvkCreateTestWindow(void);
void ac_d3d9_set_window(void *window, int available);
void tm_user32_set_screen(int w, int h);
int main(int argc, char **argv) {
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_sig; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGILL, &sa, 0);
    if (argc < 2) { fprintf(stderr, "usage: %s <game>/bin/farcry3.exe [user_dir]\n", argv[0]); return 2; }
    if (getenv("TM_TRACE")) tm_log_level = TM_LOG_TRACE;
    char game[1024]; snprintf(game, sizeof game, "%s", argv[1]);
    char *s = strrchr(game, '/'); if (s) *s = 0; else strcpy(game, ".");
    /* farcry3.exe sits in <game_root>/bin; strip trailing /bin so data_win32 is under game_root */
    char *s2 = strrchr(game, '/');
    if (s2 && !strcasecmp(s2 + 1, "bin")) *s2 = 0;
    const char *user = argc > 2 ? argv[2] : "/tmp/fc3-user";
    char temp[1100]; snprintf(temp, sizeof temp, "%s/Temp", user);
    tm_path_set_roots(game, user, temp);
    tm_user32_set_screen(1280, 720);
    if (getenv("DISPLAY")) {
        void *w = dxvkCreateTestWindow();
        if (w) ac_d3d9_set_window(w, 1); else fprintf(stderr, "no X display: rendering unavailable\n");
    }
    int r = tm_run(argv[1]);
    fprintf(stderr, "tm_run returned %d\n", r);
    return r;
}
