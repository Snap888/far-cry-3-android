# Rust Migration Log

## 2026-12-12 — Workspace, ABI and first runtime subsystem

Branch: rust, based on mod_2.

### Added
- Root Cargo workspace containing existing jit plus fc3-abi and fc3-runtime-core crates.
- ABI primitives for checked 32-bit guest addresses/ranges, x86 call-frame calculations and stable internal runtime status codes.
- Temporary reuse of the existing JIT RecompCpu structure as the authoritative CPU register layout, with size/alignment/offset regression assertions.
- First Rust runtime subsystem: checked guest-memory reads/writes for 8/16/32/64-bit little-endian values, byte ranges and fills.
- Bounds/overflow validation and unit tests for guest memory.
- GitHub Actions workflow for Rust formatting, ABI tests, runtime-core tests, JIT compilation and ABI linting.

### Deliberately unchanged
- Existing C runtime and its exported ABI; Rust memory code is not wired into live gameplay yet.
- Android application, JNI and native build.
- DXVK, D3D9 bridge, Vulkan/Turnip and audio backend.
- Localization resources and user settings.

### Validation
- First CI run exposed formatting differences in the ABI crate; corrected and pushed a follow-up.
- The corrected CI run is in progress; results are not yet available.
- APK has not been rebuilt in this stage.
- No C/C++ runtime subsystem has been switched to Rust yet.

### Next
1. Confirm CI passes for all workspace members.
2. Extract RecompCpu into fc3-abi and invert the dependency so ac-jit depends on the ABI crate.
3. Add C header layout probes and compare them with Rust in CI.
4. Add FFI adapters for the existing C guest-memory mapping, retaining C as the fallback.
5. Port allocator/VM operations, then loader and handles behind existing exported C ABI functions.
