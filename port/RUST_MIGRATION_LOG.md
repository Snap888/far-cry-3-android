# Rust Migration Log

## 2026-12-12 — Workspace, ABI extraction and PE32 groundwork

Branch: `rust`, based on `mod_2`.

### Added
- Root Cargo workspace containing the existing JIT and the Rust ABI/runtime crates.
- `fc3-abi`: checked 32-bit guest addresses/ranges, x86 call-frame calculations, stable runtime status values and the shared `RecompCpu` C-ABI structure.
- Extracted `RecompCpu` from the JIT crate into `fc3-abi`; `ac-jit` now depends on `fc3-abi`, removing the previous reverse dependency and making the ABI crate independent.
- Compile-time CPU layout assertions: 5,440-byte size, 16-byte alignment and key offsets including GPRs, XMM, host pointers and x87 windows.
- `fc3-runtime-core`: checked guest-memory access for little-endian scalar values, byte ranges and fills. It remains an isolated adapter, not yet connected to the live process mapping.
- `fc3-pe-loader`: bounds-checked PE32/i386 file parser with section and data-directory validation, RVA-to-file mapping and bounded import-string reads.
- Unit tests for guest addresses, call frames, CPU layout, memory access and PE32 parsing.
- GitHub Actions expanded to workspace tests, formatting, Clippy and an Android ARM64 Rust target check.

### Compatibility boundary — intentionally unchanged
- The live C runtime still owns guest address-space allocation, PE mapping, imports, TLS, threads and handles.
- Rust guest memory and PE parsing are not yet used by live gameplay; C remains the active fallback.
- Android launcher/JNI/Gradle/CMake, DXVK 1.9.2b, D3D9/Vulkan/Turnip, audio, controls, HUD and save handling remain unchanged.
- Localization resources remain unchanged because this stage adds no user-visible strings.

### Validation status
- The first CI attempt caught a crate-name mismatch caused by the JIT library's explicit Rust crate name (`acjit`); the ABI dependency was then inverted and the shared CPU structure extracted.
- CI was expanded after that correction. The newest run is queued/pending; its result must be checked before treating the Rust foundation as green.
- Local Cargo execution was unavailable in the current environment; no local test pass is claimed.
- No APK was built in this stage.

### Next migration steps
1. Get the full host and Android ARM64 CI matrix green; resolve any compiler/Clippy findings.
2. Add C-side `sizeof`/`offsetof` probes against `recomp_cpu_t` and compare the results with Rust in CI.
3. Build a narrow FFI adapter around the existing C guest-memory mapping, with machine-lock/synchronization guarantees and a C fallback.
4. Port VM allocation/protection/query operations behind the existing `tm_vm_*` C ABI.
5. Port PE mapping, import binding and TLS incrementally, preserving the existing import/shim behavior and the 75-import diagnostics.
6. Only after parity tests, switch runtime call sites from C to Rust; then integrate Rust builds into Android Gradle/CMake and produce a test APK.
