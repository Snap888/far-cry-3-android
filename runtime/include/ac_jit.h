/*
 * ac_jit.h - C <-> Rust FFI boundary for the clean-room on-device Lazy JIT (AC_LAZY_JIT).
 */
#ifndef AC_JIT_H
#define AC_JIT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Exported by Rust staticlib libacjit.a */
void ac_jit_set_aot_bundle(const uint8_t *ptr, size_t len);
int  ac_jit_init(const char *cache_dir, uint32_t exe_base, const uint8_t *exe_ptr,
                 uint32_t exe_size, const uint32_t *eh_vas, uint32_t eh_count);
int  ac_jit_add_image(uint32_t base, const uint8_t *ptr, uint32_t size);
void ac_jit_call(void *cpu, uintptr_t mem_base, uint32_t target_va, uint32_t expected_ret);
void ac_jit_run_unwrapped(void *cpu, uintptr_t mem_base, uint32_t target_va, uint32_t expected_ret);
void ac_jit_stats(uint64_t *compiled_out, uint64_t *cached_out);
typedef struct { uint32_t guest_va; uint32_t samples; uint64_t total_ns; } ac_jit_profile_entry;
size_t ac_jit_profile_take(ac_jit_profile_entry *out, size_t capacity);
int  ac_jit_clear_cache(const char *cache_dir);

/* Exported by C runtime for Rust JIT callbacks */
int  ac_jit_try_host(uint32_t va, uint32_t expected_ret, uint32_t *next_va);
int  ac_jit_is_eh_va(uint32_t va);
void ac_jit_fatal_unresolved(uint32_t va, uint32_t from) __attribute__((noreturn));
void ac_jit_fatal_unimpl(uint32_t va, const char *desc) __attribute__((noreturn));

/* C++ EH helper for Lazy JIT (runtime/src/eh.c) */
void tm_eh_wrap_jit(uint32_t va, uint32_t expected_ret);
uint32_t tm_eh_fill_vas(uint32_t *out, uint32_t cap);

#ifdef __cplusplus
}
#endif

#endif /* AC_JIT_H */
