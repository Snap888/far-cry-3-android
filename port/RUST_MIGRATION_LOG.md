# Rust Migration Log

## 2026-12-12 — ABI extraction, PE32 imports and guest VM groundwork

Branch: `rust`, based on `mod_2`.

### Added
- Root Cargo workspace containing the existing JIT and Rust ABI/runtime crates.
- `fc3-abi`: checked 32-bit guest addresses/ranges, x86 call-frame calculations, stable runtime status values and the shared `RecompCpu` C-ABI structure.
- Extracted `RecompCpu` and its GPR/x87 helper methods from the JIT into `fc3-abi`; `ac-jit` now depends on `fc3-abi`, removing the reverse dependency.
- Compile-time Rust CPU layout assertions: 5,440-byte size, 16-byte alignment and offsets for GPRs, XMM, host pointers and x87 windows.
- `tools/check_cpu_abi.sh`: rebuilds the exact pinned and patched pcrecomp tree, verifies its recorded tree hash, then compiles C static assertions for the native `recomp_cpu_t` size, alignment and member offsets. CI runs this probe against the actual patched C header.
- `fc3-runtime-core`: checked guest-memory access for little-endian scalar values, byte ranges and fills. This is not yet connected to the live process mapping.
- `fc3-pe-loader`: bounds-checked PE32/i386 parser, section/data-directory validation, RVA-to-file mapping, bounded strings, import descriptor parsing, and import-by-name/ordinal decoding.
- `fc3-vm`: Rust page metadata and Windows-style reserve/commit/decommit/release/protect/query behavior, top-down and bottom-up allocation, image-page marking, plus a host backend interface for mprotect/zero/discard operations.
- Regression tests for ABI, memory, PE imports, VM state transitions and JIT behavior.
- GitHub Actions for formatting, workspace tests, Android ARM64 checks, C/Rust ABI verification and strict Clippy on the new Rust foundation crates.
- CI now commits the generated root `Cargo.lock` when it is created, to keep workspace dependency resolution reproducible.

### Compatibility boundary — intentionally unchanged
- The live C runtime still owns the actual 4 GiB host reservation, VM syscalls, PE mapping, import binding, TLS, threads and handles.
- Rust Guest Memory, PE parsing and VM metadata are not yet called by live gameplay; C remains the active fallback.
- Android launcher/JNI/Gradle/CMake, DXVK 1.9.2b, D3D9/Vulkan/Turnip, audio, controls, HUD and save handling remain unchanged.
- Localization resources remain unchanged because this stage adds no user-visible strings.

### Validation status
- Workspace tests and the JIT Android ARM64 check passed in the last completed validation before the strict Clippy scope was narrowed.
- The prior full-workspace Clippy run failed because it linted legacy `ac-jit` code and surfaced 69 existing warnings. The workflow now runs `-D warnings` on the new Rust crates only; JIT remains covered by build/check and workspace tests.
- A new CI run is in progress for the narrowed lint scope, exact C ABI probe, full workspace Android ARM64 check and Cargo.lock persistence.
- No local APK build or on-device runtime test has been performed in this stage.

### Next migration steps
1. Confirm the latest full CI run passes, including C ABI, Android ARM64 and strict Clippy.
2. Add a narrow FFI adapter for the existing guest memory mapping and VM backend, with the machine-lock/synchronization guarantees required by the C runtime.
3. Port VM allocation/protection/query operations behind the existing `tm_vm_*` C ABI while retaining the C implementation as a fallback.
4. Port PE mapping, import binding and TLS incrementally, preserving current shim behavior and FC3 missing-import diagnostics.
5. Port handles, threads, TLS/FLS, then Win32 API and FC3-specific shims.
6. Only after parity tests, switch runtime call sites from C to Rust; then integrate Rust builds into Android Gradle/CMake and produce a test APK.
