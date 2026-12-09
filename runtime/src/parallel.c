/* Guest work that runs OUTSIDE the machine lock ("free regions").
 *
 * Guest threads are serialised by the machine lock (lifted `lock`-prefixed instructions
 * are plain C, and x86 code may lean on its strong memory ordering). Self-contained number
 * crunching that only reaches other threads through operating system calls can release the
 * lock for its duration (tm_free_region); every import called from inside takes it again for
 * that call (core.c: recomp_resolve). None is registered for Assassin's Creed yet: candidates
 * come from device profiles. TM_PARALLEL=0 turns the mechanism off. */
#include "tmrt.h"
#include <stdlib.h>
#include <string.h>

static int g_enabled = -1;
static int enabled(void) {
    if (g_enabled < 0) { const char *e = getenv("TM_PARALLEL"); g_enabled = !(e && *e == '0'); }
    return g_enabled;
}

/* Called once the image is mapped. */
void tm_parallel_register(void) {
    if (!enabled()) { TM_INFO("parallel regions disabled (TM_PARALLEL=0)"); return; }
}

/* Lifted-module exports pass through here when they are registered. */
recomp_func_t tm_parallel_wrap_export(const char *dll, const char *name, recomp_func_t fn) {
    (void)dll; (void)name;
    return fn;
}
