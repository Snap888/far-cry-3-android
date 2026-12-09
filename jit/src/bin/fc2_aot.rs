//! Host AOT cross-compiler for Far Cry 2 (PE32 modules -> ARM64 AOT bundle).
//!
//! Reads the user's own PC PE32 binaries (`farcry3.exe`, `FC3.dll`, `binkw32.dll`,
//! `systemdetection.dll` — read-only), maps each module at its exact runtime guest base,
//! discovers function entry points (entry, exports, TLS, SafeSEH, relocation code targets,
//! MSVC prologues, and recursive-descent CALL targets), compiles them ahead-of-time in
//! parallel via Cranelift to relocatable ARM64 (`aarch64-linux-android`) machine code, and
//! emits an `ACJIT004` bundle linked into `libfc2recomp.so` (`.rodata.aot_bundle`).
//! Any unharvested/dynamic target seamlessly falls back to on-device Lazy JIT at runtime.

use acjit::cache::{write_header, write_record};
use acjit::decoder::{decode_function, MappedPe32};
use acjit::lower::{aarch64_android_isa, compile_function, compile_function_for_isa, CompiledCode};
use iced_x86::{FlowControl, OpKind};
use std::collections::{BTreeSet, VecDeque};
use std::env;
use std::fs::{self, File};
use std::io::BufWriter;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

// Offline host AOT binary stubs for C-runtime callbacks declared in `libacjit`
// (never invoked during offline AOT compilation; only present when linked with `runtime/src/`).
#[no_mangle]
pub extern "C" fn ac_jit_try_host(_va: u32, _ret: u32, _next: *mut u32) -> i32 { 0 }
#[no_mangle]
pub extern "C" fn ac_jit_is_eh_va(_va: u32) -> i32 { 0 }
#[no_mangle]
pub extern "C" fn ac_jit_resolve_host_shim(_va: u32) -> usize { 0 }
#[no_mangle]
pub extern "C" fn ac_jit_invoke_shim(_fn_ptr: usize) {}
#[no_mangle]
pub extern "C" fn ac_jit_fatal_unresolved(va: u32, from: u32) -> ! {
    panic!("offline AOT stub ac_jit_fatal_unresolved(0x{va:08x}, 0x{from:08x})");
}
#[no_mangle]
pub extern "C" fn ac_jit_fatal_unimpl(va: u32, _desc: *const core::ffi::c_char) -> ! {
    panic!("offline AOT stub ac_jit_fatal_unimpl(0x{va:08x})");
}
#[no_mangle]
pub extern "C" fn tm_machine_yield() {}

fn rd16(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes(b[o..o + 2].try_into().unwrap())
}
fn rd32(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes(b[o..o + 4].try_into().unwrap())
}
fn wr32(b: &mut [u8], o: usize, v: u32) {
    b[o..o + 4].copy_from_slice(&v.to_le_bytes());
}

struct VirtualPe32 {
    name: String,
    image: Vec<u8>,
    base: u32,
    seeds: BTreeSet<u32>,
}

/// Map a PE32 binary into virtual memory at `forced_base` (or its preferred `ImageBase` when `None`),
/// applying HIGHLOW base relocations identically to `runtime/src/loader.c`.
fn map_pe32(name: &str, raw: &[u8], forced_base: Option<u32>) -> Result<VirtualPe32, String> {
    if raw.len() < 0x100 || &raw[0..2] != b"MZ" {
        return Err(format!("{name}: not a valid MZ/PE32 file"));
    }
    let pe_off = rd32(raw, 0x3c) as usize;
    if pe_off + 24 + 96 > raw.len() || &raw[pe_off..pe_off + 4] != b"PE\0\0" {
        return Err(format!("{name}: missing PE header"));
    }
    if rd16(raw, pe_off + 4) != 0x014c {
        return Err(format!("{name}: not an x86-32 (I386) PE"));
    }
    let nsec = rd16(raw, pe_off + 6) as usize;
    let opt_sz = rd16(raw, pe_off + 20) as usize;
    let opt = pe_off + 24;
    if rd16(raw, opt) != 0x010b {
        return Err(format!("{name}: optional header is not PE32"));
    }
    let entry_rva = rd32(raw, opt + 16);
    let linked_base = rd32(raw, opt + 28);
    let base = forced_base.unwrap_or(linked_base);
    let soi = rd32(raw, opt + 56) as usize;
    let soh = rd32(raw, opt + 60) as usize;
    if soi < 0x1000 || soi > 512 * 1024 * 1024 {
        return Err(format!("{name}: invalid SizeOfImage 0x{soi:x}"));
    }

    let mut image = vec![0u8; soi];
    let hdr_copy = soh.min(raw.len()).min(soi);
    image[..hdr_copy].copy_from_slice(&raw[..hdr_copy]);

    let sec_off = opt + opt_sz;
    for i in 0..nsec {
        let s = sec_off + i * 40;
        if s + 40 > raw.len() {
            break;
        }
        let vaddr = rd32(raw, s + 12) as usize;
        let rsize = rd32(raw, s + 16) as usize;
        let rptr = rd32(raw, s + 20) as usize;
        if rsize == 0 || rptr >= raw.len() || vaddr >= soi {
            continue;
        }
        let n = rsize.min(raw.len() - rptr).min(soi - vaddr);
        image[vaddr..vaddr + n].copy_from_slice(&raw[rptr..rptr + n]);
    }

    let delta = base.wrapping_sub(linked_base);
    let mut reloc_targets = Vec::new();
    let num_dd = rd32(&image, opt + 92) as usize;
    let dd = opt + 96;

    // Base relocations (DataDirectory[5]): apply fixups AND record relocated pointers for seed discovery.
    if num_dd > 5 && dd + 6 * 8 <= soi {
        let rel_rva = rd32(&image, dd + 5 * 8) as usize;
        let rel_sz = rd32(&image, dd + 5 * 8 + 4) as usize;
        if rel_rva > 0 && rel_rva + rel_sz <= soi {
            let mut pos = rel_rva;
            let end = rel_rva + rel_sz;
            while pos + 8 <= end {
                let page = rd32(&image, pos) as usize;
                let bsz = rd32(&image, pos + 4) as usize;
                if bsz < 8 || pos + bsz > end {
                    break;
                }
                let mut k = 8;
                while k + 2 <= bsz {
                    let w = rd16(&image, pos + k);
                    if (w >> 12) == 3 {
                        let off = page + (w & 0x0fff) as usize;
                        if off + 4 <= soi {
                            let val = rd32(&image, off).wrapping_add(delta);
                            if delta != 0 {
                                wr32(&mut image, off, val);
                            }
                            reloc_targets.push(val);
                        }
                    }
                    k += 2;
                }
                pos += bsz;
            }
        }
    }

    let pe = unsafe { MappedPe32::from_memory(base, image.as_ptr(), image.len()) };
    let mut seeds = BTreeSet::new();
    if entry_rva != 0 {
        let va = base.wrapping_add(entry_rva);
        if pe.contains_code(va) {
            seeds.insert(va);
        }
    }

    // Export directory (DataDirectory[0])
    if num_dd > 0 && dd + 8 <= soi {
        let exp_rva = rd32(&image, dd) as usize;
        let exp_sz = rd32(&image, dd + 4) as usize;
        if exp_rva > 0 && exp_rva + 40 <= soi {
            let nfuncs = rd32(&image, exp_rva + 20) as usize;
            let funcs_rva = rd32(&image, exp_rva + 28) as usize;
            if funcs_rva > 0 && funcs_rva + nfuncs.saturating_mul(4) <= soi {
                for i in 0..nfuncs {
                    let frva = rd32(&image, funcs_rva + i * 4) as usize;
                    if frva != 0 && !(frva >= exp_rva && frva < exp_rva + exp_sz) && frva < soi {
                        let va = base.wrapping_add(frva as u32);
                        if pe.contains_code(va) {
                            seeds.insert(va);
                        }
                    }
                }
            }
        }
    }

    // TLS callbacks (DataDirectory[9])
    if num_dd > 9 && dd + 10 * 8 <= soi {
        let tls_rva = rd32(&image, dd + 9 * 8) as usize;
        if tls_rva > 0 && tls_rva + 24 <= soi {
            let cb_va = rd32(&image, tls_rva + 12);
            if cb_va >= base && ((cb_va - base) as usize) + 4 <= soi {
                let mut p = (cb_va - base) as usize;
                while p + 4 <= soi {
                    let f = rd32(&image, p);
                    if f == 0 {
                        break;
                    }
                    if pe.contains_code(f) {
                        seeds.insert(f);
                    }
                    p += 4;
                }
            }
        }
    }

    // LoadConfig SafeSEH table (DataDirectory[10])
    if num_dd > 10 && dd + 11 * 8 <= soi {
        let lc_rva = rd32(&image, dd + 10 * 8) as usize;
        if lc_rva > 0 && lc_rva + 72 <= soi {
            let lc_sz = rd32(&image, lc_rva) as usize;
            if lc_sz >= 72 {
                let seh_va = rd32(&image, lc_rva + 64);
                let seh_cnt = rd32(&image, lc_rva + 68) as usize;
                if seh_va >= base && seh_cnt <= 65536 {
                    let off = (seh_va - base) as usize;
                    if off + seh_cnt.saturating_mul(4) <= soi {
                        for i in 0..seh_cnt {
                            let h = base.wrapping_add(rd32(&image, off + i * 4));
                            if pe.contains_code(h) {
                                seeds.insert(h);
                            }
                        }
                    }
                }
            }
        }
    }

    // Relocated pointers targeting code sections (vtables, function pointers, callbacks).
    for va in reloc_targets {
        if pe.contains_code(va) {
            if let Some(b) = pe.slice_from(va, 2) {
                if !b.is_empty() && b[0] != 0xCC && b[0] != 0x00 {
                    seeds.insert(va);
                }
            }
        }
    }

    // Standard MSVC x86-32 prologues directly following alignment/function padding (`0xCC`/`0x90`/`0xC3`).
    let code_start = (pe.code_lo - base) as usize;
    let code_end = ((pe.code_hi - base) as usize).min(soi);
    let mut off = code_start;
    while off + 4 <= code_end {
        let prev_pad = off == code_start
            || matches!(image[off - 1], 0xCC | 0x90 | 0xC3);
        if prev_pad {
            let b0 = image[off];
            let b1 = image[off + 1];
            let b2 = image[off + 2];
            let is_prologue = (b0 == 0x55 && b1 == 0x8B && b2 == 0xEC)
                || (b0 == 0x55 && b1 == 0x89 && b2 == 0xE5)
                || (b0 == 0x8B && b1 == 0xFF && b2 == 0x55 && image[off + 3] == 0x8B)
                || (b0 == 0x6A && b2 == 0x68);
            if is_prologue {
                seeds.insert(base.wrapping_add(off as u32));
            }
        }
        off += 1;
    }

    Ok(VirtualPe32 {
        name: name.to_string(),
        image,
        base,
        seeds,
    })
}

/// Expand seed set by iterative recursive descent over direct `CALL rel32` targets inside `pe`.
fn discover_call_targets(pe: &MappedPe32, initial: &BTreeSet<u32>) -> Vec<u32> {
    let mut all = initial.clone();
    let mut queue: VecDeque<u32> = initial.iter().copied().collect();

    while let Some(va) = queue.pop_front() {
        let Ok(decoded) = decode_function(pe, va, |_| false) else {
            continue;
        };
        for ins in decoded.instructions.values() {
            if ins.flow_control() == FlowControl::Call
                && ins.op_count() == 1
                && matches!(ins.op0_kind(), OpKind::NearBranch32 | OpKind::NearBranch16)
            {
                let target = ins.near_branch_target() as u32;
                if pe.contains_code(target) && !all.contains(&target) {
                    // Skip `jmp [iat]` thunks? No, compiling thunks is fine or they resolve fast;
                    // skip pure padding (0xCC).
                    if pe
                        .slice_from(target, 1)
                        .map(|b| b.first() != Some(&0xCC))
                        .unwrap_or(false)
                    {
                        all.insert(target);
                        queue.push_back(target);
                    }
                }
            }
        }
    }
    all.into_iter().collect()
}

struct AotStats {
    total_candidates: usize,
    compiled: usize,
    decode_skipped: usize,
    compile_skipped: usize,
    panics_caught: usize,
    code_bytes: u64,
}

fn compile_modules_aot(
    modules: &[VirtualPe32],
    out_path: &Path,
    use_aarch64: bool,
    jobs: usize,
) -> Result<AotStats, String> {
    if modules.is_empty() {
        return Err("no PE32 modules provided".into());
    }
    let exe_size = modules[0].image.len() as u64;
    if let Some(parent) = out_path.parent() {
        fs::create_dir_all(parent).map_err(|e| format!("create output dir: {e}"))?;
    }
    let out_file =
        File::create(out_path).map_err(|e| format!("create {}: {e}", out_path.display()))?;
    let writer = Mutex::new(BufWriter::with_capacity(4 * 1024 * 1024, out_file));
    write_header(&mut *writer.lock().unwrap(), exe_size)
        .map_err(|e| format!("write header: {e}"))?;

    let nthreads = jobs.max(1);
    let isa = if use_aarch64 {
        Some(aarch64_android_isa())
    } else {
        None
    };

    let mut total_candidates = 0usize;
    let compiled = AtomicUsize::new(0);
    let decode_skipped = AtomicUsize::new(0);
    let compile_skipped = AtomicUsize::new(0);
    let panics_caught = AtomicUsize::new(0);
    let code_bytes = AtomicUsize::new(0);

    for m in modules {
        let pe = unsafe { MappedPe32::from_memory(m.base, m.image.as_ptr(), m.image.len()) };
        let targets = discover_call_targets(&pe, &m.seeds);
        total_candidates += targets.len();
        eprintln!(
            "[fc2-aot] module={} base=0x{:08x} size=0x{:x} code=0x{:08x}..0x{:08x} targets={} target={} jobs={}",
            m.name,
            pe.base,
            pe.size,
            pe.code_lo,
            pe.code_hi,
            targets.len(),
            if use_aarch64 { "aarch64-linux-android" } else { "host" },
            nthreads
        );

        let next_idx = AtomicUsize::new(0);
        std::thread::scope(|s| {
            for _ in 0..nthreads {
                s.spawn(|| {
                    let mut batch: Vec<(u32, CompiledCode)> = Vec::with_capacity(64);
                    loop {
                        let i = next_idx.fetch_add(1, Ordering::Relaxed);
                        if i >= targets.len() {
                            break;
                        }
                        let va = targets[i];
                        let res = catch_unwind(AssertUnwindSafe(|| {
                            let decoded = match decode_function(&pe, va, |_| false) {
                                Ok(d) => d,
                                Err(_) => return Ok(None),
                            };
                            let cc = match isa {
                                Some(target_isa) => compile_function_for_isa(&decoded, target_isa),
                                None => compile_function(&decoded),
                            };
                            match cc {
                                Ok(c) => Ok(Some(c)),
                                Err(_) => Err(()),
                            }
                        }));
                        match res {
                            Ok(Ok(Some(cc))) => {
                                let len = cc.bytes.len();
                                batch.push((va, cc));
                                let n = compiled.fetch_add(1, Ordering::Relaxed) + 1;
                                code_bytes.fetch_add(len, Ordering::Relaxed);
                                if n % 10_000 == 0 {
                                    eprintln!("[fc2-aot] progress: {n} functions compiled...");
                                }
                            }
                            Ok(Ok(None)) => {
                                decode_skipped.fetch_add(1, Ordering::Relaxed);
                            }
                            Ok(Err(())) => {
                                compile_skipped.fetch_add(1, Ordering::Relaxed);
                            }
                            Err(_) => {
                                panics_caught.fetch_add(1, Ordering::Relaxed);
                            }
                        }
                        if batch.len() >= 64 {
                            let mut w = writer.lock().unwrap();
                            for (bva, bcc) in batch.drain(..) {
                                let _ = write_record(&mut *w, bva, 0, &bcc);
                            }
                        }
                    }
                    if !batch.is_empty() {
                        let mut w = writer.lock().unwrap();
                        for (bva, bcc) in batch.drain(..) {
                            let _ = write_record(&mut *w, bva, 0, &bcc);
                        }
                    }
                });
            }
        });
    }

    {
        use std::io::Write;
        let mut w = writer.lock().unwrap();
        w.flush().map_err(|e| format!("flush output: {e}"))?;
    }

    Ok(AotStats {
        total_candidates,
        compiled: compiled.load(Ordering::Relaxed),
        decode_skipped: decode_skipped.load(Ordering::Relaxed),
        compile_skipped: compile_skipped.load(Ordering::Relaxed),
        panics_caught: panics_caught.load(Ordering::Relaxed),
        code_bytes: code_bytes.load(Ordering::Relaxed) as u64,
    })
}

fn find_ci(dir: &Path, name: &str) -> Option<PathBuf> {
    let want = name.to_ascii_lowercase();
    let Ok(rd) = fs::read_dir(dir) else {
        return None;
    };
    for ent in rd.flatten() {
        let p = ent.path();
        if p.is_file() {
            if let Some(f) = p.file_name().and_then(|s| s.to_str()) {
                if f.to_ascii_lowercase() == want {
                    return Some(p);
                }
            }
        }
    }
    None
}

fn usage() -> ! {
    eprintln!(
        "usage: fc2-aot <farcry3.exe | bin-dir> <output.bin> [--target aarch64|host] [--jobs N]"
    );
    std::process::exit(2);
}

fn main() {
    let args: Vec<String> = env::args().skip(1).collect();
    if args.len() < 2 {
        usage();
    }
    let input = PathBuf::from(&args[0]);
    let output = PathBuf::from(&args[1]);
    let mut use_aarch64 = true;
    let mut jobs = std::thread::available_parallelism()
        .map(|n| n.get())
        .unwrap_or(4);

    let mut i = 2;
    while i < args.len() {
        match args[i].as_str() {
            "--target" => {
                i += 1;
                let t = args.get(i).unwrap_or_else(|| usage());
                use_aarch64 = match t.as_str() {
                    "aarch64" | "arm64" => true,
                    "host" => false,
                    _ => usage(),
                };
            }
            "--jobs" => {
                i += 1;
                jobs = args
                    .get(i)
                    .and_then(|s| s.parse::<usize>().ok())
                    .unwrap_or_else(|| usage());
            }
            _ => usage(),
        }
        i += 1;
    }

    let (exe_path, bin_dir) = if input.is_file() {
        let dir = input.parent().unwrap_or_else(|| Path::new(".")).to_path_buf();
        (input.clone(), dir)
    } else if input.is_dir() {
        let candidate_bin = if let Some(p) = find_ci(&input, "farcry3.exe") {
            (p, input.clone())
        } else {
            let sub = input.join("bin");
            if let Some(p) = find_ci(&sub, "farcry3.exe") {
                (p, sub)
            } else {
                eprintln!("[fc2-aot] farcry3.exe not found in {}", input.display());
                std::process::exit(1);
            }
        };
        candidate_bin
    } else {
        eprintln!("[fc2-aot] input does not exist: {}", input.display());
        std::process::exit(1);
    };

    let t0 = Instant::now();
    let exe_raw = fs::read(&exe_path).unwrap_or_else(|e| {
        eprintln!("[fc2-aot] failed to read {}: {e}", exe_path.display());
        std::process::exit(1);
    });
    let mut modules = Vec::new();
    match map_pe32("farcry3.exe", &exe_raw, None) {
        Ok(m) => modules.push(m),
        Err(e) => {
            eprintln!("[fc2-aot] error: {e}");
            std::process::exit(1);
        }
    }

    // Load bundled Far Cry 2 DLLs at their exact runtime bases (matching runtime/src/core.c).
    let dlls: &[(&str, u32)] = &[
        ("FC3.dll", 0x1000_0000),
        ("binkw32.dll", 0x1800_0000),
        ("systemdetection.dll", 0x1810_0000),
    ];
    for &(dll_name, fixed_base) in dlls {
        if let Some(p) = find_ci(&bin_dir, dll_name) {
            match fs::read(&p).and_then(|raw| {
                map_pe32(dll_name, &raw, Some(fixed_base))
                    .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))
            }) {
                Ok(m) => modules.push(m),
                Err(e) => eprintln!("[fc2-aot] warning: skipping {dll_name}: {e}"),
            }
        }
    }

    match compile_modules_aot(&modules, &output, use_aarch64, jobs) {
        Ok(st) => {
            let out_len = fs::metadata(&output).map(|m| m.len()).unwrap_or(0);
            eprintln!(
                "[fc2-aot] done in {:.1}s: modules={} compiled={}/{} (decode_skip={}, compile_skip={}, panics={}) code={:.1} MiB bundle={:.1} MiB -> {}",
                t0.elapsed().as_secs_f64(),
                modules.len(),
                st.compiled,
                st.total_candidates,
                st.decode_skipped,
                st.compile_skipped,
                st.panics_caught,
                st.code_bytes as f64 / (1024.0 * 1024.0),
                out_len as f64 / (1024.0 * 1024.0),
                output.display()
            );
            if st.compiled == 0 {
                eprintln!("[fc2-aot] error: 0 functions compiled");
                std::process::exit(1);
            }
        }
        Err(e) => {
            eprintln!("[fc2-aot] error: {e}");
            std::process::exit(1);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use acjit::arena::{CodeTable, WxArena};
    use acjit::cache::load_from_slice;

    /// Build a minimal valid PE32 binary in memory with two x86-32 functions
    /// (entry calls helper via direct CALL rel32).
    fn synthetic_pe32() -> Vec<u8> {
        let mut raw = vec![0u8; 0x2000];
        raw[0..2].copy_from_slice(b"MZ");
        wr32(&mut raw, 0x3c, 0x80);
        raw[0x80..0x84].copy_from_slice(b"PE\0\0");
        raw[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes()); // I386
        raw[0x86..0x88].copy_from_slice(&1u16.to_le_bytes()); // 1 section
        raw[0x94..0x96].copy_from_slice(&224u16.to_le_bytes()); // SizeOfOptionalHeader
        let opt = 0x98;
        raw[opt..opt + 2].copy_from_slice(&0x010bu16.to_le_bytes()); // PE32
        wr32(&mut raw, opt + 16, 0x1000); // AddressOfEntryPoint
        wr32(&mut raw, opt + 28, 0x0040_0000); // ImageBase
        wr32(&mut raw, opt + 56, 0x2000); // SizeOfImage
        wr32(&mut raw, opt + 60, 0x200); // SizeOfHeaders
        wr32(&mut raw, opt + 92, 16); // NumberOfRvaAndSizes

        let s0 = opt + 224;
        raw[s0..s0 + 5].copy_from_slice(b".text");
        wr32(&mut raw, s0 + 8, 0x1000);
        wr32(&mut raw, s0 + 12, 0x1000);
        wr32(&mut raw, s0 + 16, 0x1000);
        wr32(&mut raw, s0 + 20, 0x1000);
        wr32(&mut raw, s0 + 36, 0x6000_0020);

        // Fill .text with 0xCC padding
        raw[0x1000..0x2000].fill(0xCC);
        // fn1 at 0x00401000: push ebp; mov ebp, esp; call +0x18 (0x00401020); pop ebp; ret
        let fn1: &[u8] = &[0x55, 0x8B, 0xEC, 0xE8, 0x18, 0x00, 0x00, 0x00, 0x5D, 0xC3];
        raw[0x1000..0x1000 + fn1.len()].copy_from_slice(fn1);
        // fn2 at 0x00401020: mov eax, 7; add eax, 35; ret
        let fn2: &[u8] = &[0xB8, 7, 0, 0, 0, 0x83, 0xC0, 35, 0xC3];
        raw[0x1020..0x1020 + fn2.len()].copy_from_slice(fn2);
        raw
    }

    #[test]
    fn aot_cross_compiles_pe32_to_aarch64_and_host_roundtrip() {
        let pe = synthetic_pe32();
        let m = map_pe32("farcry3.exe", &pe, None).expect("map_pe32 failed");
        let tmp_arm = env::temp_dir().join("fc2_aot_test_arm64.bin");
        let st_arm =
            compile_modules_aot(&[m], &tmp_arm, true, 2).expect("aarch64 AOT compile failed");
        assert!(st_arm.compiled >= 2);
        let arm_bytes = fs::read(&tmp_arm).unwrap();
        assert_eq!(&arm_bytes[0..8], b"ACJIT004");
        let _ = fs::remove_file(&tmp_arm);

        let m2 = map_pe32("farcry3.exe", &pe, None).expect("map_pe32 failed");
        let tmp_host = env::temp_dir().join("fc2_aot_test_host.bin");
        let st_host =
            compile_modules_aot(&[m2], &tmp_host, false, 2).expect("host AOT compile failed");
        assert!(st_host.compiled >= 2);
        let host_bytes = fs::read(&tmp_host).unwrap();
        let arena = WxArena::new();
        let main_table = CodeTable::new();
        let eh_table = CodeTable::new();
        let loaded = load_from_slice(
            &host_bytes,
            pe.len() as u64,
            &arena,
            &main_table,
            &eh_table,
        );
        assert!(loaded >= 2);
        assert!(main_table.get(0x0040_1000).is_some());
        assert!(main_table.get(0x0040_1020).is_some());
        let _ = fs::remove_file(&tmp_host);
    }
}
