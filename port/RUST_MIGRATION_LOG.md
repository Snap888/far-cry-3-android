# Rust Migration Log

## 2026-12-12 — ABI extraction, PE32 imports and guest VM groundwork

Branch: `rust`, based on `mod_2`.

### Added
- Root Cargo workspace containing the existing JIT and the Rust ABI/runtime crates.
- `fc3-abi`: checked 32-bit guest addresses/ranges, x86 call-frame calculations, stable runtime status values and the shared `RecompCpu` C-ABI structure.
- Extracted `RecompCpu` and its GPR/x87 helper methods from the JIT into `fc3-abi`; `ac-jit` now depends on `fc3-abi`, removing the reverse dependency.
- Compile-time CPU layout assertions: 5,440-byte size, 16-byte alignment and offsets for GPRs, XMM, host pointers and x87 windows. The matching upstream C definition is patched to use native 128-bit vector types; a dedicated C header probe is the next ABI verification task.
- `fc3-runtime-core`: checked guest-memory access for little-endian scalar values, byte ranges and fills. This is not yet connected to the live process mapping.
- `fc3-pe-loader`: bounds-checked PE32/i386 parser, section/data-directory validation, RVA-to-file mapping, bounded strings, import descriptor parsing, and import-by-name/ordinal decoding.
- `fc3-vm`: Rust page metadata and Windows-style reserve/commit/decommit/release/protect/query behavior, top-down and bottom-up allocation, image-page marking, plus a host backend interface for mprotect/zero/discard operations.
- Regression tests for ABI, memory, PE imports, VM state transitions and JIT behavior.
- GitHub Actions for formatting, Workspace tests, Android ARM64 JIT checking and strict Clippy.

### Compatibility boundary — intentionally unchanged
- The live C runtime still owns the actual 4 GiB host reservation, VM syscalls, PE mapping, import binding, TLS, threads and handles.
- Rust Guest Memory, PE parsing and VM metadata are not yet called by live gameplay; C remains the active fallback.
- Android launcher/JNI/Gradle/CMake, DXVK 1.9.2b, D3D9/Vulkan/Turnip, audio, controls, HUD and save handling remain unchanged.
- Localization resources remain unchanged because this stage adds no user-visible strings.

### Validation status
- Workspace tests passed on the latest validation attempt, including the new PE import and VM tests.
- JIT cross-check for `aarch64-linux-android` passed on the preceding run.
- Strict Clippy caught a missing `GuestRange::is_empty` method and a needless VM range loop; both were corrected. The newest workflow run is still validating the corrections.
- Formatting is automatically applied to the Rust workspace in CI and committed back to the `rust` branch.
- A root workspace `Cargo.lock` is not yet committed; reproducible dependency pinning remains pending.
- No local APK build or on-device runtime test has been performed in this stage.

### Next migration steps
1. Confirm the latest full CI run passes, including strict Clippy.
2. Add a C compiler probe against the exact patched `pcrecomp/runtime/recomp32/recomp_types.h` and compare `sizeof`/`alignof`/`offsetof` with Rust.
3. Commit the root Workspace `Cargo.lock` and add Android-target checks for all Rust crates.
4. Implement a narrow FFI adapter for the existing guest memory mapping and VM backend, with the machine-lock/synchronization guarantees required by the C runtime.
5. Port VM allocation/protection/query operations behind the existing `tm_vm_*` C ABI.
6. Port PE mapping, import binding and TLS incrementally, preserving the current shim behavior and the FC3 missing-import diagnostics.
7. Port handles, threads, TLS/FLS, then Win32 API and FC3-specific shims.
8. Only after parity tests, switch runtime call sites from C to Rust; then integrate Rust builds into Android Gradle/CMake and produce a test APK.
