/* Force-included into every generated translation unit (never edited by hand
 * in generated files): host replacements for RDTSC and CPUID, plus local-state
 * overrides for SIMD/x87 helpers so they use _mb and _cpu directly. */
#pragma once
#include <time.h>
#define RECOMP_GENERATED_CODE
/* Out-of-range x87 integer stores call recomp_fist_oor() (runtime/src/core.c), which
 * can log them (TM_FIST_LOG) or apply another convention (TM_FIST_SATURATE). */
#define RECOMP_FIST_HOOK
/* Lifted functions keep the state pointer and the guest memory base in locals
 * (see recomp_types.h); switched on at the end of this file. */
#define RECOMP_LOCAL_STATE
#include "recomp_types.h"
#if defined(__aarch64__) && defined(RECOMP_FIXED_BASE) && defined(RECOMP_LOCAL_STATE)
/* Pin the guest CPU state pointer (x28) and guest memory base (x27) across all
 * lifted functions (-ffixed-x27 -ffixed-x28). Eliminates mrs TPIDR_EL0 stalls,
 * GOT loads of g_mem_base, and 2 callee-saved spills per non-leaf function.
 * Native/runtime/libc calls follow standard AAPCS64 and preserve x27/x28. */
register recomp_cpu_t *ac_reg_cpu __asm__("x28");
register uintptr_t     ac_reg_mb  __asm__("x27");
#undef RECOMP_STATE_LOCALS
#define RECOMP_STATE_LOCALS recomp_cpu_t *const _cpu = ac_reg_cpu; const uintptr_t _mb = ac_reg_mb;
#endif
static inline uint64_t tm_guest_rdtsc(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    /* virtual 1 GHz counter */
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
#define __rdtsc() tm_guest_rdtsc()
/* Virtual CPU: Pentium 4 class, x87/TSC/CX8/CMOV/MMX/SSE/SSE2 only, so every
 * CPUID-dispatched SSSE3/SSE4/AVX path in the game takes its SSE2 fallback. */
static inline void tm_guest_cpuid(uint32_t leaf) {
    g_eax = g_ebx = g_ecx = g_edx = 0;
    if (leaf == 0) { g_eax = 1; g_ebx = 0x756e6547; g_edx = 0x49656e69; g_ecx = 0x6c65746e; }
    else if (leaf == 1) { g_eax = 0x00000F29; g_ebx = 0x00040800;
        g_edx = (1u<<0)|(1u<<4)|(1u<<5)|(1u<<8)|(1u<<15)|(1u<<23)|(1u<<24)|(1u<<25)|(1u<<26); }
    else if (leaf == 0x80000000u) g_eax = 0x80000001u;
}
#undef CPUID
#define CPUID(a,b,c,d) do { RECOMP_REGS_OUT(); tm_guest_cpuid((a)); RECOMP_REGS_IN(); } while (0)

/* Local-base memory helpers (avoid reloading g_mem_base from GOT after every guest store). */
static inline __attribute__((always_inline)) V128     ac_rdv128(uintptr_t mb, uint32_t va) { V128 v; memcpy(&v, (const void *)(mb + va), 16); return v; }
static inline __attribute__((always_inline)) void     ac_wrv128(uintptr_t mb, uint32_t va, V128 v) { memcpy((void *)(mb + va), &v, 16); }
static inline __attribute__((always_inline)) uint64_t ac_rdm64(uintptr_t mb, uint32_t va) { uint64_t v; memcpy(&v, (const void *)(mb + va), 8); return v; }
static inline __attribute__((always_inline)) void     ac_wrm64(uintptr_t mb, uint32_t va, uint64_t v) { memcpy((void *)(mb + va), &v, 8); }
static inline __attribute__((always_inline)) uint32_t ac_rdm32(uintptr_t mb, uint32_t va) { uint32_t v; memcpy(&v, (const void *)(mb + va), 4); return v; }
static inline __attribute__((always_inline)) void     ac_wrm32(uintptr_t mb, uint32_t va, uint32_t v) { memcpy((void *)(mb + va), &v, 4); }
static inline __attribute__((always_inline)) float    ac_rdmf32(uintptr_t mb, uint32_t va) { float v; memcpy(&v, (const void *)(mb + va), 4); return v; }
static inline __attribute__((always_inline)) double   ac_rdmf64(uintptr_t mb, uint32_t va) { double v; memcpy(&v, (const void *)(mb + va), 8); return v; }
static inline __attribute__((always_inline)) void     ac_rep_movs(uintptr_t mb, uint32_t dst, uint32_t src, uint32_t n, uint32_t esz, int df) {
    uint32_t b = n * esz;
    if (!b) return;
    if (df > 0) {
        if (dst > src && dst - src < b) {
            for (uint32_t i = 0; i < b; i += esz) {
                uint32_t t; memcpy(&t, (const void *)(mb + (uint32_t)(src + i)), esz);
                memcpy((void *)(mb + (uint32_t)(dst + i)), &t, esz);
            }
        } else memmove((void *)(mb + dst), (const void *)(mb + src), b);
    } else {
        if (dst < src && src - dst < b) {
            for (uint32_t i = 0; i < b; i += esz) {
                uint32_t t; memcpy(&t, (const void *)(mb + (uint32_t)(src - i)), esz);
                memcpy((void *)(mb + (uint32_t)(dst - i)), &t, esz);
            }
        } else memmove((void *)(mb + (uint32_t)(dst - b + esz)), (const void *)(mb + (uint32_t)(src - b + esz)), b);
    }
}

#if defined(RECOMP_X87_WINDOW) && defined(RECOMP_CPU_STRUCT)
/* Local-_cpu x87 stack window helpers: out-of-line cold recentre avoids inlining
 * two 64-byte memmoves at every fld/fstp site (which bloated sub_00A84FF0 to 80 KB);
 * _fp_top is derived from c_fp_sp (recentre preserves sp & 7), dropping a read-modify-write
 * on every push/pop. */
#if defined(__aarch64__) && defined(__clang__)
void ac_fp_recentre(recomp_cpu_t *c) __attribute__((cold, preserve_most));
#else
void ac_fp_recentre(recomp_cpu_t *c) __attribute__((cold));
#endif
static inline __attribute__((always_inline)) void ac_fp_push(recomp_cpu_t *c, double val) {
    int sp = c->c_fp_sp;
    if (__builtin_expect(sp <= 8, 0)) { ac_fp_recentre(c); sp = c->c_fp_sp; }
    sp--;
    c->c_fp_sp = sp;
    c->c_st_win[sp] = val;
    c->c_st_i64_win[sp] = 0;
}
static inline __attribute__((always_inline)) double ac_fp_pop(recomp_cpu_t *c) {
    int sp = c->c_fp_sp;
    double val = c->c_st_win[sp];
    sp++;
    c->c_fp_sp = sp;
    if (__builtin_expect(sp > RECOMP_X87_SLOTS - 9, 0)) ac_fp_recentre(c);
    return val;
}
#endif

#ifdef RECOMP_FAST_CALLS
/* Inline 2048-entry direct-mapped L1 indirect-call cache (defined in runtime/src/core.c). */
#ifdef RECOMP_REG_ABI
typedef struct { uint32_t va; uintptr_t tagged; } ac_ic_entry_t;
extern __attribute__((visibility("hidden"))) ac_ic_entry_t ac_ic_cache[2048];
static inline __attribute__((always_inline)) uintptr_t ac_resolve_inline_tagged(uint32_t va) {
    uint32_t slot = ((va >> 4) ^ (va >> 13)) & 2047u;
    if (__builtin_expect(ac_ic_cache[slot].va == va, 1)) return ac_ic_cache[slot].tagged;
    return ac_resolve_tagged(va);
}
#else
typedef struct { uint32_t va; recomp_func_t fn; } ac_ic_entry_t;
extern __attribute__((visibility("hidden"))) ac_ic_entry_t ac_ic_cache[2048];
static inline __attribute__((always_inline)) recomp_func_t ac_resolve_inline(uint32_t va) {
    uint32_t slot = ((va >> 4) ^ (va >> 13)) & 2047u;
    if (__builtin_expect(ac_ic_cache[slot].va == va, 1)) return ac_ic_cache[slot].fn;
    return recomp_resolve(va);
}
#endif
#endif

/* Must stay last: from here on (the lifted function bodies) the state pointer and the
 * memory base are the function's own locals. */
#include "recomp_local_state.h"

#ifdef RECOMP_LOCAL_STATE_ON
#define rdv128(va)               ac_rdv128(_mb, (uint32_t)(va))
#define wrv128(va, v)            ac_wrv128(_mb, (uint32_t)(va), (v))
#define rdm64(va)                ac_rdm64(_mb, (uint32_t)(va))
#define wrm64(va, v)             ac_wrm64(_mb, (uint32_t)(va), (v))
#define rdm32(va)                ac_rdm32(_mb, (uint32_t)(va))
#define wrm32(va, v)             ac_wrm32(_mb, (uint32_t)(va), (v))
#define rdmf32(va)               ac_rdmf32(_mb, (uint32_t)(va))
#define rdmf64(va)               ac_rdmf64(_mb, (uint32_t)(va))
#define recomp_rep_movs(d,s,n,e,df) ac_rep_movs(_mb, (uint32_t)(d), (uint32_t)(s), (uint32_t)(n), (uint32_t)(e), (df))
#define simd_cvt_i32(v)          simd_cvt_i32_mxcsr((v), _cpu->c_mxcsr)
#if defined(RECOMP_X87_WINDOW) && defined(RECOMP_CPU_STRUCT)
#undef fp_push
#undef fp_pop
#undef _fp_top
#define fp_push(val) ac_fp_push(_cpu, (val))
#define fp_pop()     ac_fp_pop(_cpu)
#define _fp_top      (RECOMP_X87_SLOTS / 2 - _cpu->c_fp_sp)
#endif
#endif

#if defined(RECOMP_FAST_CALLS) && !defined(RECOMP_TRACE) && !defined(RECOMP_NATIVE_RANGE)
/* Release-mode fast calls: skip per-call g_cur_func and g_icall_trace ring writes,
 * and resolve cached indirect targets inline without calling recomp_resolve(). */
#undef RECOMP_ENTER
#define RECOMP_ENTER(va) RECOMP_FLAGS_IN()
#ifdef RECOMP_REG_ABI
#undef RECOMP_CALL
#define RECOMP_CALL(func) do { \
    PUSH32(esp, RECOMP_RETADDR); \
    RECOMP_FLAGS_OUT(); \
    RECOMP_XMM_OUT(); \
    recomp_regs_t _r = func(RECOMP_FN_ARGS); \
    RECOMP_REGS_UNPACK(_r); \
    RECOMP_XMM_IN(); \
} while (0)
#undef RECOMP_ICALL
#define RECOMP_ICALL(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    uintptr_t _t = ac_resolve_inline_tagged(_va); \
    if (__builtin_expect(_t != 0, 1)) { \
        PUSH32(esp, RECOMP_RETADDR); \
        RECOMP_FLAGS_OUT(); \
        RECOMP_XMM_OUT(); \
        recomp_regs_t _r; \
        if (__builtin_expect((_t & 1u) == 0, 1)) { \
            _r = ((recomp_func_t)_t)(RECOMP_FN_ARGS); \
        } else { \
            _r = ac_call_shim_reg(RECOMP_FN_ARGS, (recomp_shim_t)(_t & ~(uintptr_t)1)); \
        } \
        RECOMP_REGS_UNPACK(_r); \
        RECOMP_XMM_IN(); \
    } else { \
        RECOMP_REGS_OUT(); \
        RECOMP_MISS("ICALL", _va); \
        RECOMP_REGS_IN(); \
        eax = 0; \
    } \
} while (0)
#undef RECOMP_ITAIL
#define RECOMP_ITAIL(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    uintptr_t _t = ac_resolve_inline_tagged(_va); \
    if (__builtin_expect(_t != 0, 1)) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_XMM_OUT(); \
        if (__builtin_expect((_t & 1u) == 0, 1)) { \
            return ((recomp_func_t)_t)(RECOMP_FN_ARGS); \
        } \
        return ac_call_shim_reg(RECOMP_FN_ARGS, (recomp_shim_t)(_t & ~(uintptr_t)1)); \
    } else if (_va == RECOMP_RETADDR) { \
        RECOMP_RETURN(); \
    } else { \
        RECOMP_REGS_OUT(); \
        RECOMP_MISS("ITAIL", _va); \
        RECOMP_REGS_IN(); \
        RECOMP_RETURN(); \
    } \
} while (0)
#else
#undef RECOMP_CALL
#define RECOMP_CALL(func) do { \
    PUSH32(esp, RECOMP_RETADDR); \
    RECOMP_FLAGS_OUT(); \
    RECOMP_REGS_OUT(); \
    func(); \
    RECOMP_REGS_IN(); \
} while (0)
#undef RECOMP_ICALL
#define RECOMP_ICALL(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    recomp_func_t _fn = ac_resolve_inline(_va); \
    if (__builtin_expect(_fn != NULL, 1)) { \
        PUSH32(esp, RECOMP_RETADDR); \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        _fn(); \
        RECOMP_REGS_IN(); \
    } else { \
        RECOMP_MISS("ICALL", _va); \
        eax = 0; \
    } \
} while (0)
#undef RECOMP_ITAIL
#define RECOMP_ITAIL(target_va) do { \
    uint32_t _va = (uint32_t)(target_va); \
    recomp_func_t _fn = ac_resolve_inline(_va); \
    if (__builtin_expect(_fn != NULL, 1)) { \
        RECOMP_FLAGS_OUT(); \
        RECOMP_REGS_OUT(); \
        _fn(); \
        RECOMP_REGS_IN(); \
    } else if (_va == RECOMP_RETADDR) { \
    } else { \
        RECOMP_MISS("ITAIL", _va); \
    } \
} while (0)
#endif
#endif
