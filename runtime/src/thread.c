/*
 * thread.c - guest threads on host pthreads, TEB/PEB, TLS/FLS slots,
 * thread objects and the boot sequence.
 */
#define _GNU_SOURCE
#include "tmrt.h"
extern uint32_t tm_loaded_module_for_addr(uint32_t addr);
extern const char *tm_loaded_module_name(uint32_t base);
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <sched.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

static volatile int32_t g_main_os_tid = 0;
int32_t tm_main_os_tid(void) { return g_main_os_tid; }

struct tm_thread {
    tm_object obj;            /* waitable: signaled on exit */
    uint32_t tid;
    uint32_t teb;
    uint32_t stack_lo, stack_hi;
    uint32_t start, param;
    uint32_t exit_code;       /* STILL_ACTIVE = 259 */
    int suspended;
    int priority;
    jmp_buf exit_jmp;
    pthread_t host;
};

#ifdef RECOMP_CPU_STRUCT
/* In the per-thread state object: no thread-local lookup on the hot paths
 * (critical sections, TLS slots, last error). Host threads that never ran guest
 * code have no state object and read as "no thread". */
#define t_self (*(tm_thread **)&RECOMP_CPU->c_host[0])
#define T_SELF_OK tm_cpu_bound()
#else
static __thread tm_thread *t_self;
#define T_SELF_OK 1
#endif
static uint32_t g_peb;
static uint32_t g_next_tid = 0x1004;
static pthread_mutex_t g_tid_mu = PTHREAD_MUTEX_INITIALIZER;
#define MAX_THREADS 1024
static tm_thread *g_threads[MAX_THREADS];

tm_thread *tm_thread_self(void) { return T_SELF_OK ? t_self : NULL; }
uint32_t tm_thread_teb(void) { return T_SELF_OK && t_self ? t_self->teb : 0; }
uint32_t tm_thread_id(void) { return T_SELF_OK && t_self ? t_self->tid : 0; }
void *tm_thread_get_self(void) { return T_SELF_OK ? (void *)t_self : NULL; }
void  tm_thread_set_self(void *p) { t_self = (tm_thread *)p; }
uint32_t tm_peb(void) { return g_peb; }
uint32_t tm_get_last_error(void) { return T_SELF_OK && t_self ? rd32(t_self->teb + 0x34) : 0; }
void tm_set_last_error(uint32_t e) { if (T_SELF_OK && t_self) wr32(t_self->teb + 0x34, e); }

static void build_peb(void) {
    if (g_peb) return;
    g_peb = tm_galloc(0x1000);
    uint32_t p = g_peb;
    wr8(p + 2, 0);                         /* BeingDebugged */
    wr32(p + 8, g_image.image_base);       /* ImageBaseAddress */
    wr32(p + 0x18, tm_heap_process());     /* ProcessHeap */
    wr32(p + 0x64, 4);                     /* NumberOfProcessors */
    wr32(p + 0xA4, 6);                     /* OSMajorVersion: Windows 7 SP1 */
    wr32(p + 0xA8, 1);
    wr16(p + 0xAC, 7601);
    wr32(p + 0xB0, 2);                     /* VER_PLATFORM_WIN32_NT */
}

static tm_thread *thread_new(uint32_t stack_size) {
    tm_thread *t = calloc(1, sizeof *t);
    t->obj.kind = TMO_THREAD;
    t->obj.manual_reset = 1;
    t->exit_code = 259;
    pthread_mutex_lock(&g_tid_mu);
    t->tid = g_next_tid; g_next_tid += 4;
    for (int i = 0; i < MAX_THREADS; i++) if (!g_threads[i]) { g_threads[i] = t; break; }
    pthread_mutex_unlock(&g_tid_mu);
    if (stack_size < (1u << 20)) stack_size = 1u << 20;
    stack_size = (stack_size + 0xFFFF) & ~0xFFFFu;
    t->stack_lo = tm_vm_alloc(0, stack_size, 0x3000, 4);
    if (!t->stack_lo) tm_fatal("guest stack allocation failed (%u bytes)", stack_size);
    t->stack_hi = t->stack_lo + stack_size;
    t->teb = tm_vm_alloc(0, 0x2000, 0x3000, 4);
    uint32_t teb = t->teb;
    wr32(teb + 0x00, 0xFFFFFFFFu);         /* SEH chain end */
    wr32(teb + 0x04, t->stack_hi);
    wr32(teb + 0x08, t->stack_lo);
    wr32(teb + 0x18, teb);                 /* Self */
    wr32(teb + 0x20, 0x1234);              /* pid */
    wr32(teb + 0x24, t->tid);
    wr32(teb + 0x30, g_peb);
    tm_tls_thread_init(teb);
    return t;
}

static void bind_thread(tm_thread *t) {
    t_self = t;
    g_fs_base = t->teb;
    g_esp = t->stack_hi - 64;
    g_ebp = 0;
    g_fpu_cw = 0x027F;
    g_mxcsr = 0x1F80;
}

int tm_thread_attach_main(uint32_t stack_size) {
    build_peb();
    tm_thread *t = thread_new(stack_size);
    t->host = pthread_self();
    bind_thread(t);
    return 0;
}

void tm_thread_attach_worker(uint32_t stack_size) {
    tm_machine_lock();
    tm_thread *t = thread_new(stack_size);
    t->host = pthread_self();
    bind_thread(t);
    tm_tls_callbacks(2);
    tm_machine_unlock();
}

uint32_t tm_thread_lookup_tid(uint32_t tid, tm_thread **out) {
    pthread_mutex_lock(&g_tid_mu);
    for (int i = 0; i < MAX_THREADS; i++) if (g_threads[i] && g_threads[i]->tid == tid) { *out = g_threads[i]; pthread_mutex_unlock(&g_tid_mu); return 1; }
    pthread_mutex_unlock(&g_tid_mu);
    return 0;
}

static void thread_finish(tm_thread *t, uint32_t code) {
    tm_sync_lock();
    t->exit_code = code;
    t->obj.signaled = 1;
    tm_sync_wake(&t->obj);
    tm_sync_unlock();
}

extern int tm_machine_held(void);
extern int tm_parallel_jit_enabled(void);

static void *thread_main(void *arg) {
    tm_thread *t = arg;
    tm_machine_lock();
    bind_thread(t);
    /* wait while suspended (ResumeThread clears it) */
    while (t->suspended) {
        tm_machine_unlock();
        tm_sync_lock();
        while (t->suspended) tm_sync_wait(0xFFFFFFFFu, 0);
        tm_sync_unlock();
        tm_machine_lock();
    }
    uint32_t code;
    if (setjmp(t->exit_jmp) == 0) {
        tm_tls_callbacks(2);   /* DLL_THREAD_ATTACH */
        TM_INFO("guest thread %u starts at %08X(%08X)", t->tid, t->start, t->param);
#ifdef AC_LAZY_JIT
        if (tm_parallel_jit_enabled()) tm_machine_unlock();
#endif
        uint32_t start_module = tm_loaded_module_for_addr(t->start);
        const char *start_module_name = start_module ? tm_loaded_module_name(start_module) : NULL;
        TM_INFO("guest thread %u ENTER start=%08X module=%s base=%08X rva=%08X param=%08X ecx=%08X esp=%08X ebp=%08X",
                t->tid, t->start, start_module_name ? start_module_name : "<image-or-thunk>",
                start_module, start_module ? t->start - start_module : 0,
                t->param, g_ecx, g_esp, g_ebp);
        /* Dump the shared FC3.dll thread-entry bytes and its per-thread context. */
        if (start_module && t->start >= start_module &&
            t->start - start_module == 0x4C3E0u) {
            const uint8_t *entry = (const uint8_t *)G2H(t->start);
            char hex[3 * 64 + 1];
            for (unsigned i = 0; i < 64; i++)
                snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02X%s",
                         entry[i], i == 63 ? "" : " ");
            TM_INFO("guest thread %u FC3_ENTRY_BYTES rva=0004C3E0: %s", t->tid, hex);
            uint32_t obj_vtable = rd32(t->param);
            uint32_t virtual_method = rd32(obj_vtable + 0x34);
            int32_t rel_call = (int32_t)rd32(t->start + 24);
            uint32_t second_call = t->start + 28 + (uint32_t)rel_call;
            uint32_t vm_module = tm_loaded_module_for_addr(virtual_method);
            uint32_t call_module = tm_loaded_module_for_addr(second_call);
            TM_INFO("guest thread %u FC3_ENTRY_DISPATCH object=%08X vtable=%08X vslot34=%08X module=%s base=%08X rva=%08X second_call=%08X rel=%08X call_module=%s call_base=%08X call_rva=%08X",
                    t->tid, t->param, obj_vtable, virtual_method,
                    vm_module ? tm_loaded_module_name(vm_module) : "<image-or-thunk>",
                    vm_module, vm_module ? virtual_method - vm_module : 0,
                    second_call, (uint32_t)rel_call,
                    call_module ? tm_loaded_module_name(call_module) : "<image-or-thunk>",
                    call_module, call_module ? second_call - call_module : 0);
            uint32_t vm_target = 0;
            if (rd8(virtual_method) == 0xE9)
                vm_target = virtual_method + 5u + (uint32_t)(int32_t)rd32(virtual_method + 1);
            const uint8_t *vm_code = (const uint8_t *)G2H(virtual_method);
            const uint8_t *call_code = (const uint8_t *)G2H(second_call);
            char vm_hex[3 * 64 + 1], call_hex[3 * 64 + 1];
            for (unsigned i = 0; i < 64; i++) {
                snprintf(vm_hex + i * 3, sizeof(vm_hex) - i * 3, "%02X%s",
                         vm_code[i], i == 63 ? "" : " ");
                snprintf(call_hex + i * 3, sizeof(call_hex) - i * 3, "%02X%s",
                         call_code[i], i == 63 ? "" : " ");
            }
            TM_INFO("guest thread %u FC3_VMETHOD_BYTES addr=%08X: %s", t->tid, virtual_method, vm_hex);
            TM_INFO("guest thread %u FC3_COMMON_CALL_BYTES addr=%08X: %s", t->tid, second_call, call_hex);
            if (vm_target) {
                const uint8_t *target_code = (const uint8_t *)G2H(vm_target);
                char target_hex[3 * 96 + 1];
                for (unsigned i = 0; i < 96; i++)
                    snprintf(target_hex + i * 3, sizeof(target_hex) - i * 3, "%02X%s",
                             target_code[i], i == 95 ? "" : " ");
                uint32_t target_module = tm_loaded_module_for_addr(vm_target);
                TM_INFO("guest thread %u FC3_VMETHOD_TARGET addr=%08X module=%s base=%08X rva=%08X",
                        t->tid, vm_target,
                        target_module ? tm_loaded_module_name(target_module) : "<image-or-thunk>",
                        target_module, target_module ? vm_target - target_module : 0);
                TM_INFO("guest thread %u FC3_VMETHOD_TARGET_BYTES addr=%08X: %s",
                        t->tid, vm_target, target_hex);
            }
            /*
             * The worker trampoline dispatches the real work through vtable+0x18
             * inside FC3.dll+0x4C140. Capture that slot and the worker state
             * separately from vtable+0x34 (which is only the event trace thunk).
             */
            uint32_t worker_method = rd32(obj_vtable + 0x18);
            uint32_t worker_method30 = rd32(obj_vtable + 0x30);
            TM_INFO("guest thread %u FC3_WORKER_DISPATCH object=%08X vtable=%08X vslot18=%08X vslot30=%08X object_state30=%08X",
                    t->tid, t->param, obj_vtable, worker_method, worker_method30,
                    rd32(t->param + 0x30));
            if (worker_method) {
                uint32_t worker_target = worker_method;
                if (rd8(worker_method) == 0xE9)
                    worker_target = worker_method + 5u + (uint32_t)(int32_t)rd32(worker_method + 1);
                /*
                 * CMobileEventPollingThread (FC3.dll RVA 0x13A2970) polls
                 * its work object at +0xCC and waits on the event at +0xC4.
                 * Capture initial values before entering its long-running
                 * worker loop; this is observational and does not touch them.
                 */
                uint32_t worker_base = tm_loaded_module_for_addr(worker_method);
                if (worker_base && worker_target >= worker_base &&
                    worker_target - worker_base == 0x13A2970u) {
                    uint32_t event_va = rd32(t->param + 0xC4);
                    uint32_t work_va = rd32(t->param + 0xCC);
                    TM_INFO("guest thread %u FC3_MOBILE_POLL_INIT object=%08X state=%08X event_handle=%08X work_context=%08X event_words=%08X,%08X work_words=%08X,%08X,%08X,%08X",
                            t->tid, t->param, rd32(t->param + 0x30),
                            event_va, work_va,
                            rd32(t->param + 0xC4), rd32(t->param + 0xC8),
                            rd32(t->param + 0xCC), rd32(t->param + 0xD0),
                            rd32(t->param + 0xD4), rd32(t->param + 0xD8));
                }
                const uint8_t *worker_code = (const uint8_t *)G2H(worker_method);
                char worker_hex[3 * 96 + 1];
                for (unsigned i = 0; i < 96; i++)
                    snprintf(worker_hex + i * 3, sizeof(worker_hex) - i * 3, "%02X%s",
                             worker_code[i], i == 95 ? "" : " ");
                uint32_t worker_module = tm_loaded_module_for_addr(worker_method);
                TM_INFO("guest thread %u FC3_WORKER_METHOD addr=%08X module=%s base=%08X rva=%08X bytes=%s",
                        t->tid, worker_method,
                        worker_module ? tm_loaded_module_name(worker_module) : "<image-or-thunk>",
                        worker_module, worker_module ? worker_method - worker_module : 0,
                        worker_hex);
                if (worker_target != worker_method) {
                    const uint8_t *target_code = (const uint8_t *)G2H(worker_target);
                    char target_hex[3 * 96 + 1];
                    for (unsigned i = 0; i < 96; i++)
                        snprintf(target_hex + i * 3, sizeof(target_hex) - i * 3, "%02X%s",
                                 target_code[i], i == 95 ? "" : " ");
                    uint32_t target_module = tm_loaded_module_for_addr(worker_target);
                    TM_INFO("guest thread %u FC3_WORKER_TARGET addr=%08X module=%s base=%08X rva=%08X bytes=%s",
                            t->tid, worker_target,
                            target_module ? tm_loaded_module_name(target_module) : "<image-or-thunk>",
                            target_module, target_module ? worker_target - target_module : 0,
                            target_hex);
                }
            }
            TM_INFO("guest thread %u FC3_ENTRY_CTX +00=%08X +04=%08X +08=%08X +0C=%08X +10=%08X +14=%08X +18=%08X +1C=%08X +20=%08X +24=%08X +28=%08X +2C=%08X +30=%08X +34=%08X +38=%08X +3C=%08X",
                    t->tid, rd32(t->param), rd32(t->param + 4), rd32(t->param + 8), rd32(t->param + 12),
                    rd32(t->param + 16), rd32(t->param + 20), rd32(t->param + 24), rd32(t->param + 28),
                    rd32(t->param + 32), rd32(t->param + 36), rd32(t->param + 40), rd32(t->param + 44),
                    rd32(t->param + 48), rd32(t->param + 52), rd32(t->param + 56), rd32(t->param + 60));
        }
        code = tm_call_guest(t->start, 1, t->param);
        TM_INFO("guest thread %u RETURN start=%08X code=%u eax=%08X ecx=%08X edx=%08X ebx=%08X esi=%08X edi=%08X esp=%08X ebp=%08X cur=%08X",
                t->tid, t->start, code, g_eax, g_ecx, g_edx, g_ebx, g_esi, g_edi, g_esp, g_ebp, g_cur_func);
    } else {
        code = t->exit_code == 259 ? 0 : t->exit_code;
    }
    if (!tm_machine_held()) tm_machine_lock();
    TM_INFO("guest thread %u exited with %u", t->tid, code);
    thread_finish(t, code);
    tm_machine_unlock();
    return NULL;
}

/* CreateThread core; returns handle, writes tid. */
uint32_t tm_create_thread(uint32_t stack_size, uint32_t start, uint32_t param, uint32_t flags, uint32_t *tid_out) {
    tm_thread *t = thread_new(stack_size);
    t->start = start; t->param = param;
    t->suspended = (flags & 4) ? 1 : 0;
    uint32_t h = tm_handle_new(&t->obj);
    t->obj.refs++;  /* the running thread keeps itself alive */
    if (tid_out) *tid_out = t->tid;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 32u << 20);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t->host, &a, thread_main, t) != 0) tm_fatal("pthread_create failed");
    pthread_attr_destroy(&a);
    return h;
}

void tm_exit_thread(uint32_t code) {
    tm_thread *t = t_self;
    if (!t || !t->start) {
        TM_INFO("ExitThread on the main thread -> process exit %u", code);
        g_guest_exit_code = (int)code;
        g_guest_exit_requested = 1;
        if (tm_machine_held()) tm_machine_unlock();
        _exit((int)code);
    }
    t->exit_code = code;
    longjmp(t->exit_jmp, 1);
}

int tm_resume_thread(uint32_t h, uint32_t *prev) {
    tm_object *o = tm_handle_get(h, TMO_THREAD);
    if (!o) return 0;
    tm_thread *t = (tm_thread *)o;
    tm_sync_lock();
    *prev = (uint32_t)t->suspended;
    if (t->suspended) t->suspended--;
    tm_sync_broadcast();
    tm_sync_unlock();
    return 1;
}

uint32_t tm_thread_exit_code(uint32_t h, int *ok) {
    if (h == TM_PSEUDO_THREAD) { *ok = 1; return 259; }
    tm_object *o = tm_handle_get(h, TMO_THREAD);
    if (!o) { *ok = 0; return 0; }
    *ok = 1;
    return ((tm_thread *)o)->exit_code;
}

uint32_t tm_thread_handle_tid(uint32_t h) {
    if (h == TM_PSEUDO_THREAD) return tm_thread_id();
    tm_object *o = tm_handle_get(h, TMO_THREAD);
    return o ? ((tm_thread *)o)->tid : 0;
}

int *tm_thread_priority_ptr(uint32_t h) {
    if (h == TM_PSEUDO_THREAD) return T_SELF_OK && t_self ? &t_self->priority : NULL;
    tm_object *o = tm_handle_get(h, TMO_THREAD);
    return o ? &((tm_thread *)o)->priority : NULL;
}

/* ------------------------------------------------ TLS / FLS slots in the TEB */
static uint8_t g_tls_used[1088];
static pthread_mutex_t g_tls_mu = PTHREAD_MUTEX_INITIALIZER;

uint32_t tm_tls_alloc(void) {
    pthread_mutex_lock(&g_tls_mu);
    for (uint32_t i = 0; i < 64; i++) if (!g_tls_used[i]) { g_tls_used[i] = 1; pthread_mutex_unlock(&g_tls_mu); return i; }
    pthread_mutex_unlock(&g_tls_mu);
    return 0xFFFFFFFFu;
}
int tm_tls_free(uint32_t i) {
    if (i >= 64) return 0;
    pthread_mutex_lock(&g_tls_mu);
    g_tls_used[i] = 0;
    pthread_mutex_unlock(&g_tls_mu);
    /* clear the slot in every live thread */
    for (int k = 0; k < MAX_THREADS; k++) if (g_threads[k]) wr32(g_threads[k]->teb + 0xE10 + 4 * i, 0);
    return 1;
}
uint32_t tm_tls_get(uint32_t i) { return i < 64 && T_SELF_OK && t_self ? rd32(t_self->teb + 0xE10 + 4 * i) : 0; }
int tm_tls_set(uint32_t i, uint32_t v) { if (i >= 64 || !T_SELF_OK || !t_self) return 0; wr32(t_self->teb + 0xE10 + 4 * i, v); return 1; }

/* ------------------------------------------------ boot */
/* TM_WATCHDOG=first[,every] (seconds): request guest-thread register snapshots.
 * The signal handler must remain async-signal-safe: it only copies TLS registers
 * into a fixed-size record and writes to a nonblocking pipe. Logging, formatting,
 * guest-memory reads and mutex acquisition happen on a separate reader thread.
 * Calling TM_ERR from a signal handler can deadlock if the signal interrupts a
 * guest thread while log_sink holds its mutex (which also blocks the Android UI). */
#include <signal.h>
#include <fcntl.h>
#ifndef __ANDROID__
#include <execinfo.h>
#endif
typedef struct watchdog_record {
    uint32_t tid, func, eax, ecx, edx, ebx, esi, edi, esp, ebp;
} watchdog_record;
static int g_watchdog_pipe[2] = {-1, -1};

static void watchdog_sig(int sig) {
    (void)sig;
    if (g_watchdog_pipe[1] < 0 || !tm_cpu_bound()) return;
    watchdog_record r;
    r.tid = tm_thread_id();
    r.func = g_cur_func;
    r.eax = g_eax;
    r.ecx = g_ecx;
    r.edx = g_edx;
    r.ebx = g_ebx;
    r.esi = g_esi;
    r.edi = g_edi;
    r.esp = g_esp;
    r.ebp = g_ebp;
    /* write() is async-signal-safe; O_NONBLOCK prevents a full pipe from
     * stalling the guest thread being inspected. A dropped record is harmless. */
    (void)write(g_watchdog_pipe[1], &r, sizeof(r));
}
static void *watchdog_log_main(void *arg) {
    (void)arg;
    watchdog_record r;
    for (;;) {
        ssize_t n = read(g_watchdog_pipe[0], &r, sizeof(r));
        if (n == (ssize_t)sizeof(r)) {
            TM_ERR("WD tid=%u func=%08X eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X esp=%08X ebp=%08X",
                   r.tid, r.func, r.eax, r.ebx, r.ecx, r.edx, r.esi, r.edi, r.esp, r.ebp);
            /* Capture guest return addresses for every thread. A thread may be
             * stuck before DXVK reaches a D3D9 draw call; EIP alone is not enough
             * to distinguish an idle worker from a failed initialization path. */
            if (r.esp >= 0x10000u && r.esp < 0xF0000000u) {
                TM_ERR("WD_STACK tid=%u esp=%08X words=%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X",
                       r.tid, r.esp,
                       rd32(r.esp), rd32(r.esp + 4u), rd32(r.esp + 8u), rd32(r.esp + 12u),
                       rd32(r.esp + 16u), rd32(r.esp + 20u), rd32(r.esp + 24u), rd32(r.esp + 28u),
                       rd32(r.esp + 32u), rd32(r.esp + 36u), rd32(r.esp + 40u), rd32(r.esp + 44u));
            }
            if (r.ebp >= r.esp && r.ebp < r.esp + 0x20000u) {
                uint32_t frame = r.ebp;
                uint32_t chain[8] = { 0 };
                for (unsigned i = 0; i < 8; i++) {
                    uint32_t next = rd32(frame);
                    uint32_t ret = rd32(frame + 4u);
                    chain[i] = ret;
                    if (next <= frame || next >= r.esp + 0x20000u) break;
                    frame = next;
                }
                TM_ERR("WD_EBP_CHAIN tid=%u ebp=%08X ret=%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X",
                       r.tid, r.ebp,
                       chain[0], chain[1], chain[2], chain[3],
                       chain[4], chain[5], chain[6], chain[7]);
            }
            if (r.func == 0x105A9374u && r.esi >= 0x10000u && r.esi < 0xF0000000u) {
                uint32_t wait_handle = rd32(r.esi + 0x1F0u);
                uint32_t target_module = tm_loaded_module_for_addr(wait_handle);
                TM_ERR("WD_FC3_OBJECT_FIELD tid=%u esi=%08X field=%08X value=%08X target_module=%s target_base=%08X target_rva=%08X stack=%08X,%08X,%08X,%08X,%08X,%08X,%08X,%08X",
                       r.tid, r.esi, r.esi + 0x1F0u, wait_handle,
                       target_module ? tm_loaded_module_name(target_module) : "<not-in-module>",
                       target_module, target_module ? wait_handle - target_module : 0,
                       rd32(r.esp), rd32(r.esp + 4), rd32(r.esp + 8), rd32(r.esp + 12),
                       rd32(r.esp + 16), rd32(r.esp + 20), rd32(r.esp + 24), rd32(r.esp + 28));
                /*
                 * FC3.dll+0x5A9374 calls an internal helper at +0x1A with
                 * (this+0x1F0, -1). The +0x1F0 value is opaque, not a Win32 HANDLE.
                 * Capture the helper's actual code to identify the blocked path.
                 */
                uint32_t call_va = r.func + 0x1Au;
                uint32_t call_target = 0;
                if (rd8(call_va) == 0xE8) {
                    call_target = call_va + 5u + (uint32_t)(int32_t)rd32(call_va + 1u);
                    uint32_t call_module = tm_loaded_module_for_addr(call_target);
                    const uint8_t *call_bytes = (const uint8_t *)G2H(call_target);
                    char call_hex[3 * 96 + 1];
                    for (unsigned i = 0; i < 96; i++)
                        snprintf(call_hex + i * 3, sizeof(call_hex) - i * 3, "%02X%s",
                                 call_bytes[i], i == 95 ? "" : " ");
                    TM_ERR("WD_FC3_CALL_TARGET tid=%u call=%08X target=%08X module=%s base=%08X rva=%08X this=%08X arg=-1 bytes=%s",
                           r.tid, call_va, call_target,
                           call_module ? tm_loaded_module_name(call_module) : "<image-or-thunk>",
                           call_module, call_module ? call_target - call_module : 0,
                           r.esi + 0x1F0u, call_hex);
                } else {
                    TM_ERR("WD_FC3_CALL_TARGET tid=%u call=%08X opcode=%02X (expected E8)",
                           r.tid, call_va, rd8(call_va));
                }
                uint32_t caller_return = rd32(r.esp);
                if (caller_return >= 5u) {
                    uint32_t caller_start = caller_return - 5u;
                    const uint8_t *caller_bytes = (const uint8_t *)G2H(caller_start);
                    char caller_hex[3 * 32 + 1];
                    for (unsigned i = 0; i < 32; i++)
                        snprintf(caller_hex + i * 3, sizeof(caller_hex) - i * 3, "%02X%s",
                                 caller_bytes[i], i == 31 ? "" : " ");
                    TM_ERR("WD_FC3_CALLER tid=%u return=%08X bytes_at_return_minus_5=%s",
                           r.tid, caller_return, caller_hex);
                }
                uint32_t func_module = tm_loaded_module_for_addr(r.func);
                if (func_module) {
                    const uint8_t *bytes = (const uint8_t *)G2H(r.func);
                    char hex[3 * 32 + 1];
                    for (unsigned i = 0; i < 32; i++)
                        snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02X%s", bytes[i], i == 31 ? "" : " ");
                    TM_ERR("WD_FC3_FUNCTION_BYTES tid=%u func=%08X module=%s rva=%08X bytes=%s",
                           r.tid, r.func, tm_loaded_module_name(func_module), r.func - func_module, hex);
                }
            }
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n <= 0) {
            break;
        }
    }
    return NULL;
}
static void *watchdog_main(void *arg) {
    int first = ((int *)arg)[0], every = ((int *)arg)[1];
    sleep((unsigned)first);
    for (;;) {
        TM_ERR("==== watchdog: state of all guest threads ====");
        pthread_mutex_lock(&g_tid_mu);
        for (int i = 0; i < MAX_THREADS; i++)
            if (g_threads[i] && g_threads[i]->exit_code == 259 && g_threads[i]->host)
                pthread_kill(g_threads[i]->host, SIGUSR2);
        pthread_mutex_unlock(&g_tid_mu);
        if (every <= 0) break;
        sleep((unsigned)every);
    }
    return NULL;
}
static void watchdog_start(void) {
    static int cfg[2];
    const char *e = getenv("TM_WATCHDOG");
    if (!e || sscanf(e, "%d,%d", &cfg[0], &cfg[1]) < 1 || cfg[0] <= 0) return;
    if (pipe(g_watchdog_pipe) != 0) {
        g_watchdog_pipe[0] = g_watchdog_pipe[1] = -1;
        TM_WARN("watchdog disabled: cannot create snapshot pipe");
        return;
    }
    int flags = fcntl(g_watchdog_pipe[1], F_GETFL, 0);
    if (flags >= 0) fcntl(g_watchdog_pipe[1], F_SETFL, flags | O_NONBLOCK);
    pthread_t logger;
    if (pthread_create(&logger, NULL, watchdog_log_main, NULL) != 0) {
        close(g_watchdog_pipe[0]); close(g_watchdog_pipe[1]);
        g_watchdog_pipe[0] = g_watchdog_pipe[1] = -1;
        TM_WARN("watchdog disabled: cannot start snapshot logger");
        return;
    }
    pthread_detach(logger);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = watchdog_sig; sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR2, &sa, NULL);
    pthread_t t;
    if (pthread_create(&t, NULL, watchdog_main, cfg) == 0) pthread_detach(t);
    else TM_WARN("watchdog snapshot scheduler could not start");
}

void ac_game_register(void);
#ifdef AC_LAZY_JIT
#include "ac_jit.h"
#endif
int tm_run(const char *exe_path) {
#ifdef __linux__
    g_main_os_tid = (int32_t)syscall(SYS_gettid);
#endif
    if (tm_mem_init() != 0) return 90;
    tm_shims_register_all();
    if (tm_load_image(exe_path) != 0) return 91;
    tm_bind_imports();
    tm_machine_lock();
    tm_thread_attach_main(16u << 20);
    watchdog_start();
#ifdef AC_LAZY_JIT
    {
        extern const uint8_t ac_aot_bundle_start[] __attribute__((weak));
        extern const uint8_t ac_aot_bundle_end[]   __attribute__((weak));
        char cdir[1100];
        const char *env_cdir = getenv("AC_JIT_CACHE_DIR");
        if (env_cdir && *env_cdir) snprintf(cdir, sizeof cdir, "%s", env_cdir);
        else snprintf(cdir, sizeof cdir, "%s/jit-cache", g_user_dir);
        int has_aot = 0;
        if (ac_aot_bundle_start && ac_aot_bundle_end && ac_aot_bundle_end > ac_aot_bundle_start) {
            ac_jit_set_aot_bundle(ac_aot_bundle_start, (size_t)(ac_aot_bundle_end - ac_aot_bundle_start));
            has_aot = 1;
        }
        uint32_t eh_vas[256];
        uint32_t eh_n = tm_eh_fill_vas(eh_vas, 256);
        ac_jit_init(cdir, g_image.image_base, (const uint8_t *)G2H(g_image.image_base),
                    g_image.size_of_image, eh_vas, eh_n);
        uint64_t comp = 0, cached = 0;
        ac_jit_stats(&comp, &cached);
        tm_status("Image mapped (%s, %llu precompiled/cached functions)",
                  has_aot ? "AOT + Lazy-JIT fallback" : "Lazy JIT",
                  (unsigned long long)cached);
    }
#else
    tm_status("Image mapped, %u lifted functions available", recomp_dispatch_count);
#endif
    tm_parallel_register();   /* functions that run outside the machine lock */
    ac_game_register();       /* Assassin's Creed specifics (ac_game.c) */
    tm_load_lifted_modules(); /* bundled DLLs recompiled as extra modules */
    tm_tls_callbacks(1);      /* DLL_PROCESS_ATTACH */
    tm_status("Running original entry point %08X", g_image.entry);
#ifdef AC_LAZY_JIT
    if (tm_parallel_jit_enabled()) {
        TM_INFO("Lazy JIT multi-core parallel execution enabled (TM_PARALLEL_JIT=1)");
        tm_machine_unlock();
    }
#endif
    uint32_t r = tm_call_guest(g_image.entry, 0);
    if (!tm_machine_held()) tm_machine_lock();
    TM_INFO("entry returned %u", r);
    tm_machine_unlock();
    return (int)r;
}

/* OpenThread: a new handle to a running guest thread, by id. */
uint32_t tm_thread_handle_for_id(uint32_t tid) {
    tm_thread *t = NULL;
    if (!tm_thread_lookup_tid(tid, &t) || !t) return 0;
    return tm_handle_new(&t->obj);
}
