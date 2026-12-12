# Rust Migration Log

## 2026-12-12 — Foundation bootstrap

Branch: rust, based on mod_2.

### Added
- Root Cargo workspace containing the existing jit crate and new fc3-abi crate.
- Initial ABI primitives: checked 32-bit guest addresses/ranges, guest call-frame calculations, stable runtime status codes.
- Re-export of the existing JIT RecompCpu definition as the temporary authoritative register-state layout.
- ABI unit tests for overflow handling, x86 stack layout and CPU-state size/alignment/offsets.
- GitHub Actions workflow for formatting, ABI tests, JIT compilation and ABI linting.

### Deliberately unchanged
- Existing C runtime and its exported ABI.
- Android application, JNI and native build.
- DXVK, D3D9 bridge, Vulkan/Turnip and audio backend.
- Localization resources and user settings.

### Validation status
- GitHub Actions is configured; remote CI result is pending.
- Android APK has not been rebuilt in this bootstrap step.
- No C/C++ runtime subsystem has been switched to Rust yet.

### Next
1. Run CI and resolve workspace/build issues.
2. Extract the CPU ABI definition into fc3-abi and make ac-jit depend on it, removing the temporary reverse dependency.
3. Add C header layout probes and compare them with Rust at build/test time.
4. Implement a checked guest-memory abstraction and begin replacing one leaf runtime module behind the existing C ABI.
