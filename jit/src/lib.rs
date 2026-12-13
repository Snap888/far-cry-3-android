//! Clean-room on-device x86-32 -> ARM64/x86-64 Lazy JIT engine (`libacjit.a`).
//! Compiles PE32 functions lazily from the user's legally owned `AssassinsCreed_Dx9.exe`
//! and `binkw32.dll` directly in guest memory, persisting relocatable ARM64/x86-64 code
//! to an ASLR-safe on-device cache.

pub mod arena;
pub mod cache;
pub mod cpu;
pub mod decoder;
pub mod helpers;
pub mod lower;
pub mod lower_fp;
pub mod mmx;
pub mod sha256;
pub mod x87;

use crate::arena::{CodeTable, WxArena};
use crate::cache::{DiskCache, FLAG_EH_BODY};
use crate::cpu::{AcJitFn, RecompCpu};
use crate::decoder::MappedPe32;
use core::ffi::{c_char, CStr};
use std::cell::Cell;
use std::collections::HashSet;
use std::sync::atomic::{AtomicPtr, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Mutex, OnceLock, RwLock};

static AOT_BUNDLE_PTR: AtomicPtr<u8> = AtomicPtr::new(core::ptr::null_mut());
static AOT_BUNDLE_LEN: AtomicUsize = AtomicUsize::new(0);

/* Low-overhead cross-thread Lazy-JIT sampler. One guest dispatch in 256 is timed with
 * CLOCK_THREAD_CPUTIME_ID; samples are grouped by guest function VA. Timings are
 * inclusive: a guest function's measured interval includes nested guest calls. */
const JIT_PROFILE_SLOTS: usize = 256;
const JIT_PROFILE_MASK: u64 = 255;

const JIT_PROFILE_GLOBAL_SLOTS: usize = 4096;

struct JitProfileSlot {
    va: AtomicU32,
    samples: AtomicU32,
    total_ns: AtomicU64,
}
impl JitProfileSlot {
    const fn new() -> Self {
        Self {
            va: AtomicU32::new(0),
            samples: AtomicU32::new(0),
            total_ns: AtomicU64::new(0),
        }
    }
}
static JIT_PROFILE_STATE: OnceLock<Box<[JitProfileSlot]>> = OnceLock::new();

std::thread_local! {
    static JIT_PROFILE_CALLS: Cell<u64> = const { Cell::new(0) };
}
static JIT_PROFILE_ENABLED: OnceLock<bool> = OnceLock::new();

#[repr(C)]
#[derive(Clone, Copy)]
pub struct AcJitProfileEntry { pub guest_va: u32, pub samples: u32, pub total_ns: u64 }

#[inline]
fn jit_profile_enabled() -> bool {
    *JIT_PROFILE_ENABLED.get_or_init(|| {
        std::env::var_os("FC3_JIT_PROFILE").map(|v| v != "0").unwrap_or(false)
    })
}

#[inline]
fn jit_profile_record(va: u32, elapsed_ns: u64) {
    if va == 0 { return; }
    let slots = JIT_PROFILE_STATE.get_or_init(|| {
        (0..JIT_PROFILE_GLOBAL_SLOTS)
            .map(|_| JitProfileSlot::new())
            .collect::<Vec<_>>()
            .into_boxed_slice()
    });
    let start = (va.wrapping_mul(0x9E37_79B1) >> 20) as usize;
    for probe in 0..JIT_PROFILE_GLOBAL_SLOTS {
        let slot = &slots[(start + probe) & (JIT_PROFILE_GLOBAL_SLOTS - 1)];
        let current = slot.va.load(Ordering::Relaxed);
        if current == va {
            slot.samples.fetch_add(1, Ordering::Relaxed);
            slot.total_ns.fetch_add(elapsed_ns, Ordering::Relaxed);
            return;
        }
        if current == 0 {
            if slot.va.compare_exchange(0, va, Ordering::AcqRel, Ordering::Relaxed).is_ok() {
                slot.samples.fetch_add(1, Ordering::Relaxed);
                slot.total_ns.fetch_add(elapsed_ns, Ordering::Relaxed);
                return;
            }
            if slot.va.load(Ordering::Relaxed) == va {
                slot.samples.fetch_add(1, Ordering::Relaxed);
                slot.total_ns.fetch_add(elapsed_ns, Ordering::Relaxed);
                return;
            }
        }
    }
}

#[inline(always)]
unsafe fn call_guest_profiled(profile_enabled: bool, f: AcJitFn, cpu: *mut RecompCpu, mem_base: usize, va: u32) -> u32 {
    if !profile_enabled {
        return f(cpu, mem_base);
    }
    let sample = JIT_PROFILE_CALLS.with(|calls| {
        let next = calls.get().wrapping_add(1);
        calls.set(next);
        next & JIT_PROFILE_MASK == 0
    });
    if sample {
        let start = tm_thread_cpu_ns();
        let next = f(cpu, mem_base);
        jit_profile_record(va, tm_thread_cpu_ns().saturating_sub(start));
        next
    } else {
        f(cpu, mem_base)
    }
}

extern "C" {
    /// Implemented in `runtime/src/core.c` when built with `-DAC_LAZY_JIT`.
    /// Returns 1 if `va` was handled by host (manual override, import shim, lifted export,
    /// or EH wrapper), writing the next VA into `*next_va`. Returns 0 if normal guest code.
    fn ac_jit_try_host(va: u32, expected_ret: u32, next_va: *mut u32) -> i32;
    fn ac_jit_resolve_host_shim(va: u32, out_shim: *mut usize, out_export_va: *mut u32) -> i32;
    fn ac_jit_invoke_shim(fn_ptr: usize);
    fn ac_jit_is_eh_va(va: u32) -> i32;
    fn ac_jit_fatal_unresolved(va: u32, from: u32) -> !;
    fn tm_thread_cpu_ns() -> u64;
}

struct JitEngine {
    images: RwLock<Vec<MappedPe32>>,
    eh_vas: RwLock<HashSet<u32>>,
    main_table: CodeTable,
    eh_body_table: CodeTable,
    arena: WxArena,
    compile_lock: Mutex<()>,
    cache: RwLock<Option<DiskCache>>,
    compiled_count: AtomicU64,
    cached_count: AtomicU64,
}

impl JitEngine {
    fn new() -> Self {
        Self {
            images: RwLock::new(Vec::new()),
            eh_vas: RwLock::new(HashSet::new()),
            main_table: CodeTable::new(),
            eh_body_table: CodeTable::new(),
            arena: WxArena::new(),
            compile_lock: Mutex::new(()),
            cache: RwLock::new(None),
            compiled_count: AtomicU64::new(0),
            cached_count: AtomicU64::new(0),
        }
    }

    fn is_eh(&self, va: u32) -> bool {
        if let Ok(set) = self.eh_vas.read() {
            if set.contains(&va) {
                return true;
            }
        }
        unsafe { ac_jit_is_eh_va(va) != 0 }
    }

    fn find_or_compile(&self, target: u32, eh_body: bool) -> Option<AcJitFn> {
        let table = if eh_body {
            &self.eh_body_table
        } else {
            &self.main_table
        };
        if let Some(f) = table.get(target) {
            return Some(f);
        }

        let _guard = self.compile_lock.lock().unwrap();
        if let Some(f) = table.get(target) {
            return Some(f);
        }

        let imgs = self.images.read().unwrap();
        let pe = imgs.iter().find(|p| p.contains_code(target))?;

        let eh_set = self.eh_vas.read().unwrap();
        let decoded = match decoder::decode_function(pe, target, |va| eh_set.contains(&va)) {
            Ok(d) => d,
            Err(e) => {
                eprintln!("ac_jit decode_err target=0x{target:08x} err={e}");
                return None;
            }
        };
        drop(eh_set);

        let compiled = match lower::compile_function(&decoded) {
            Ok(c) => c,
            Err(e) => {
                eprintln!("ac_jit compile_err target=0x{target:08x} err={e}");
                return None;
            }
        };

        if let Ok(cache_guard) = self.cache.read() {
            if let Some(ref dc) = *cache_guard {
                let flags = if eh_body { FLAG_EH_BODY } else { 0 };
                dc.append(target, flags, &compiled);
            }
        }

        let mut patched = compiled.bytes;
        if let Err(e) = lower::patch_relocs(&mut patched, &compiled.relocs) {
            eprintln!("ac_jit reloc_err target=0x{target:08x} err={e}");
            return None;
        }

        let ptr = match self.arena.emit(&patched) {
            Ok(p) => p,
            Err(e) => {
                eprintln!("ac_jit arena_err target=0x{target:08x} err={e}");
                return None;
            }
        };

        let func: AcJitFn = unsafe { core::mem::transmute(ptr) };
        table.insert(target, func);
        let n = self.compiled_count.fetch_add(1, Ordering::Relaxed) + 1;
        if n <= 16 || (n & (n - 1)) == 0 {
            eprintln!(
                "ac_jit compiled count={n} target=0x{target:08x} insns={} bytes={} relocs={}",
                decoded.instructions.len(),
                patched.len(),
                compiled.relocs.len()
            );
        }
        Some(func)
    }

    fn find_or_compile_host_shim(&self, va: u32, fn_ptr: usize, lockfree: bool) -> Option<AcJitFn> {
        if let Some(f) = self.main_table.get(va) {
            return Some(f);
        }
        let _guard = self.compile_lock.lock().unwrap();
        if let Some(f) = self.main_table.get(va) {
            return Some(f);
        }
        let invoke = if lockfree { 0 } else { ac_jit_invoke_shim as *const () as usize };
        let code = crate::lower::compile_host_shim_trampoline(fn_ptr, invoke).ok()?;
        let ptr = self.arena.emit(&code).ok()?;
        let func: AcJitFn = unsafe { core::mem::transmute(ptr) };
        self.main_table.insert(va, func);
        Some(func)
    }

    #[inline(always)]
    unsafe fn run_loop(&self, cpu: *mut RecompCpu, mem_base: usize, target_va: u32, expected_ret: u32, first_unwrapped: bool) {
        // Resolve the opt-in profiler once per guest entry, not on every dispatch.
        let profile_enabled = jit_profile_enabled();
        let mut va = target_va;
        let mut unwrap_once = first_unwrapped;

        while va != expected_ret {
            if unwrap_once {
                unwrap_once = false;
                if let Some(f) = self.find_or_compile(va, true) {
                    (*cpu).c_cur_func = va;
                    va = call_guest_profiled(profile_enabled, f, cpu, mem_base, va);
                    continue;
                }
                ac_jit_fatal_unresolved(va, (*cpu).c_cur_func);
            }

            // Ultra-fast probe-0 path for compiled guest functions AND cached host shim trampolines.
            if let Some(f) = self.main_table.get(va) {
                if va < 0xFFE0_0000 {
                    (*cpu).c_cur_func = va;
                }
                va = if va < 0xFFE0_0000 { call_guest_profiled(profile_enabled, f, cpu, mem_base, va) } else { f(cpu, mem_base) };
                continue;
            }

            // Cacheable host shims (D3D9 COM, Win32, CRT, manual overrides) and lifted DLL exports:
            // emit a tiny in-memory trampoline into `main_table` so subsequent calls hit inline fast_blk.
            let mut shim_fn: usize = 0;
            let mut exp_va: u32 = 0;
            let kind = ac_jit_resolve_host_shim(va, &mut shim_fn, &mut exp_va);
            if (kind == 1 || kind == 3) && shim_fn != 0 {
                if let Some(f) = self.find_or_compile_host_shim(va, shim_fn, kind == 3) {
                    va = f(cpu, mem_base);
                    continue;
                }
            } else if kind == 2 && exp_va != 0 && !self.is_eh(exp_va) {
                if let Some(f) = self.find_or_compile(exp_va, false) {
                    self.main_table.insert(va, f);
                    (*cpu).c_cur_func = exp_va;
                    va = call_guest_profiled(profile_enabled, f, cpu, mem_base, exp_va);
                    continue;
                }
            }

            // Fallback: uncacheable host overrides, IAT slots, missing imports, trace mode, and EH wrappers.
            let mut next_va: u32 = 0;
            if ac_jit_try_host(va, expected_ret, &mut next_va) != 0 {
                va = next_va;
                continue;
            }

            // Normal guest code: compile lazily and insert into `main_table`.
            let is_eh = self.is_eh(va);
            if let Some(f) = self.find_or_compile(va, is_eh) {
                (*cpu).c_cur_func = va;
                va = call_guest_profiled(profile_enabled, f, cpu, mem_base, va);
                continue;
            }

            ac_jit_fatal_unresolved(va, (*cpu).c_cur_func);
        }
    }
}

static ENGINE: OnceLock<JitEngine> = OnceLock::new();

fn engine() -> &'static JitEngine {
    ENGINE.get_or_init(JitEngine::new)
}

pub fn ac_jit_code_table_slots() -> u64 {
    engine().main_table.slots_ptr() as u64
}

/// Register an optional precompiled ARM64 AOT bundle linked into `libfc2recomp.so`
/// (present only in Self-Build AOT APKs; NULL in clean-room Lazy-JIT APKs).
#[no_mangle]
pub unsafe extern "C" fn ac_jit_set_aot_bundle(ptr: *const u8, len: usize) {
    AOT_BUNDLE_PTR.store(ptr as *mut u8, Ordering::Release);
    AOT_BUNDLE_LEN.store(len, Ordering::Release);
}

/// Initialize the Lazy JIT engine with the main PE32 image (`farcry3.exe`)
/// and optional persistent on-device cache directory.
#[no_mangle]
pub unsafe extern "C" fn ac_jit_init(
    cache_dir: *const c_char,
    exe_base: u32,
    exe_ptr: *const u8,
    exe_size: u32,
    eh_vas: *const u32,
    eh_count: u32,
) -> i32 {
    let eng = engine();
    if !eh_vas.is_null() && eh_count > 0 {
        let mut set = eng.eh_vas.write().unwrap();
        let slice = core::slice::from_raw_parts(eh_vas, eh_count as usize);
        for &va in slice {
            set.insert(va);
        }
    }

    if exe_ptr.is_null() || exe_size < 0x1000 {
        return -1;
    }

    let pe = MappedPe32::from_memory(exe_base, exe_ptr, exe_size as usize);
    let code_lo = pe.code_lo;
    let code_hi = pe.code_hi;
    {
        let mut imgs = eng.images.write().unwrap();
        imgs.clear();
        imgs.push(pe);
    }

    // Fingerprint first 4 MiB of the mapped image (fast, unique per build) for the cache key.
    let fp_len = (exe_size as usize).min(4 * 1024 * 1024);
    let fp_slice = core::slice::from_raw_parts(exe_ptr, fp_len);
    let sha16 = sha256::hex16(&sha256::sha256(fp_slice));

    let aot_ptr = AOT_BUNDLE_PTR.load(Ordering::Acquire);
    let aot_len = AOT_BUNDLE_LEN.load(Ordering::Acquire);
    let aot_loaded = if !aot_ptr.is_null() && aot_len >= 24 {
        let aot_slice = core::slice::from_raw_parts(aot_ptr, aot_len);
        cache::load_from_slice(
            aot_slice,
            exe_size as u64,
            &eng.arena,
            &eng.main_table,
            &eng.eh_body_table,
        )
    } else {
        0
    };

    let mut disk_loaded = 0u64;
    if !cache_dir.is_null() {
        if let Ok(dir) = CStr::from_ptr(cache_dir).to_str() {
            let (dc, loaded) = DiskCache::open_and_load(
                dir,
                &sha16,
                exe_size as u64,
                &eng.arena,
                &eng.main_table,
                &eng.eh_body_table,
            );
            disk_loaded = loaded;
            *eng.cache.write().unwrap() = dc;
        }
    }
    eng.cached_count
        .store(aot_loaded + disk_loaded, Ordering::Relaxed);

    eprintln!(
        "ac_jit_init base=0x{exe_base:08x} size=0x{exe_size:x} code=0x{code_lo:08x}..0x{code_hi:08x} sha16={sha16} aot={aot_loaded} cached={disk_loaded}"
    );
    0
}

/// Register an additional PE32 image mapped into guest memory (e.g. `binkw32.dll` at `0x18000000`).
#[no_mangle]
pub unsafe extern "C" fn ac_jit_add_image(base: u32, ptr: *const u8, size: u32) -> i32 {
    if ptr.is_null() || size < 0x1000 {
        return -1;
    }
    let pe = MappedPe32::from_memory(base, ptr, size as usize);
    eprintln!(
        "ac_jit_add_image base=0x{base:08x} size=0x{size:x} code=0x{:08x}..0x{:08x}",
        pe.code_lo, pe.code_hi
    );
    engine().images.write().unwrap().push(pe);
    0
}

/// Main guest call trampoline invoked by both C runtime (`tm_call_guest_v`) and JIT `CALL` instructions.
#[no_mangle]
pub unsafe extern "C" fn ac_jit_call(
    cpu: *mut RecompCpu,
    mem_base: usize,
    target_va: u32,
    expected_ret: u32,
) {
    engine().run_loop(cpu, mem_base, target_va, expected_ret, false);
}

/// Run an EH-wrapped function body (or catch continuation) without re-triggering `tm_eh_wrap`.
#[no_mangle]
pub unsafe extern "C" fn ac_jit_run_unwrapped(
    cpu: *mut RecompCpu,
    mem_base: usize,
    target_va: u32,
    expected_ret: u32,
) {
    engine().run_loop(cpu, mem_base, target_va, expected_ret, true);
}

/// Query JIT statistics for live UI progress display.
#[no_mangle]
pub unsafe extern "C" fn ac_jit_stats(compiled_out: *mut u64, cached_out: *mut u64) {
    let eng = engine();
    if !compiled_out.is_null() {
        *compiled_out = eng.compiled_count.load(Ordering::Relaxed);
    }
    if !cached_out.is_null() {
        *cached_out = eng.cached_count.load(Ordering::Relaxed);
    }
}

/// Drain sampled guest-function timings across all host threads, sorted by sampled CPU time.
#[no_mangle]
pub unsafe extern "C" fn ac_jit_profile_take(out: *mut AcJitProfileEntry, capacity: usize) -> usize {
    if out.is_null() || capacity == 0 || !jit_profile_enabled() { return 0; }
    let Some(slots) = JIT_PROFILE_STATE.get() else { return 0; };
    let mut entries = Vec::with_capacity(JIT_PROFILE_GLOBAL_SLOTS);
    for slot in slots.iter() {
        let va = slot.va.load(Ordering::Relaxed);
        if va == 0 { continue; }
        let samples = slot.samples.swap(0, Ordering::AcqRel);
        let total_ns = slot.total_ns.swap(0, Ordering::AcqRel);
        if samples != 0 && total_ns != 0 {
            entries.push(AcJitProfileEntry { guest_va: va, samples, total_ns });
        }
    }
    entries.sort_unstable_by(|a, b| b.total_ns.cmp(&a.total_ns));
    let written = entries.len().min(capacity);
    for (index, entry) in entries.into_iter().take(written).enumerate() {
        out.add(index).write(entry);
    }
    written
}

/// Delete all persisted `acjit-v*.bin` cache files in `cache_dir`.
#[no_mangle]
pub unsafe extern "C" fn ac_jit_clear_cache(cache_dir: *const c_char) -> i32 {
    if cache_dir.is_null() {
        return 0;
    }
    let Ok(dir) = CStr::from_ptr(cache_dir).to_str() else {
        return 0;
    };
    DiskCache::clear_dir(dir) as i32
}
