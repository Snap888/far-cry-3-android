# Rust Rewrite Plan

Target branch: `rust` (forked from `mod_2`).

## Goal

Move the project-owned implementation toward Rust while preserving the current Android APK, game compatibility, save data, input behavior, Vulkan driver support, localization, and reproducible build. The existing Rust/Cranelift JIT is the foundation, not a component to replace.

This is an incremental, testable migration. The C/C++ implementation remains the reference backend until each Rust subsystem passes parity tests on host and Android. Do not delete a working implementation merely because a Rust skeleton exists.

## Current architecture (baseline)

- `jit/`: Rust x86-32 to ARM64 Lazy JIT and AOT compiler (already Rust).
- `runtime/src/`: C Win32 compatibility runtime, loader, memory, threading, synchronization, imports, audio and Far Cry 3 shims.
- `gfx/d3d9/`: C++ D3D9 guest COM bridge.
- `gfx/dxvk9/`: Android-adapted DXVK 1.9.2b C++/Vulkan backend.
- `android/app/`: Java Android launcher, game importer, driver manager, touch controls, logging/export and localized resources.
- `android/native/`, `host/`: JNI/platform entry points and native host harness.
- `tools/`: build, analysis, packaging and device scripts.

## Migration principles

1. Keep the existing C ABI and guest calling conventions stable during the transition.
2. Introduce Rust modules behind narrow `extern "C"` interfaces; migrate one subsystem at a time.
3. Use `#[repr(C)]`, fixed-width integer types and explicit ownership at every FFI boundary.
4. Never unwind a Rust panic across JNI, C ABI, guest code, or graphics-driver callbacks. Convert failures to explicit error codes/log events.
5. Preserve Win32 observable semantics: handles, wait results, TLS, fibers, callbacks, structure packing, last-error behavior and 32-bit pointer/address rules.
6. Keep DXVK and other third-party code in their upstream language unless a separately justified replacement exists. The target is project-owned code, not a ground-up rewrite of Vulkan drivers.
7. Maintain Android arm64-v8a support, 16 KiB page compatibility, Vulkan/Turnip selection, AAudio, and the existing clean-room/legal boundaries.
8. Every new user-visible string must be added to every locale package (EN, DE, ES, FR, IT, RU); Russian remains fully supported.
9. Keep the C backend buildable until Rust parity is demonstrated. Provide a feature flag to switch implementations during development.

## Proposed Rust workspace

- `rust/Cargo.toml`: workspace root and shared dependency policy.
- `rust/crates/abi/`: C-compatible public ABI, guest types, constants and layout assertions.
- `rust/crates/runtime-core/`: guest memory, dispatch, handles, synchronization, TLS and thread state.
- `rust/crates/win32/`: Win32 API compatibility and import implementations.
- `rust/crates/fc3-shims/`: FC3/Uplay, Win32 extras, XAudio2 and game-specific shims.
- `rust/crates/audio/`: mixer and Android AAudio adapter.
- `rust/crates/d3d9-bridge/`: Rust-owned D3D9 COM bridge and resource/state translation; interoperate with DXVK through a stable C ABI.
- `rust/crates/android-bridge/`: JNI-facing Rust services where Android framework access is needed.
- Existing `jit/` is integrated as a workspace member after checking dependency/build compatibility.

The Android Activity/UI may remain a thin Kotlin/Java shell where Android SDK lifecycle, SAF and platform UI APIs make that the safer boundary. The goal is to move application logic into Rust, not to create fragile reimplementations of Android framework APIs.

## Migration order and acceptance gates

### Phase 0 — Baseline and inventory
- Record current source ownership, exported symbols, imported Win32 APIs, structure layouts and build variants.
- Capture host and Android build/test baselines.
- Add FFI inventory and ABI/layout regression tests before replacing implementation.

### Phase 1 — ABI and runtime foundation
- Define guest CPU state, memory access, handles, errors, callbacks and platform hooks in `abi`.
- Add compile-time size/alignment/offset checks against existing C headers.
- Implement logging, diagnostics and bounded guest-memory access in Rust.
- Acceptance: identical ABI layouts; no guest address truncation; existing Lazy JIT links and starts.

### Phase 2 — Core runtime
- Port memory, dispatch, loader, synchronization, TLS/threading and exception support in dependency order.
- Preserve strict unresolved-import diagnostics and FC3's fiber/loopback networking behavior.
- Acceptance: runtime unit tests, host smoke test, Android launch and import-resolution parity.

### Phase 3 — Win32 and FC3 compatibility
- Port kernel32/file/string/user32/COM/input/network APIs and FC3/Uplay shims in small groups.
- Track every import/export and behavior with tests; prioritize the known FC3.dll unresolved imports from device logs.
- Acceptance: no regression in import binding, save/load, menu flow, controller/touch input or gameplay transitions.

### Phase 4 — Audio and graphics bridge
- Port project-owned DirectSound/XAudio2 mixer and D3D9 bridge incrementally.
- Keep DXVK 1.9.2b as the Vulkan implementation; use a stable C ABI at the boundary.
- Acceptance: audio output, textures, render targets, shaders, frame pacing and Turnip/System driver fallback on device.

### Phase 5 — Android app logic
- Move driver management, game import/validation, settings, control profiles, log collection and save management behind Rust services.
- Retain a thin Android UI/lifecycle adapter if needed.
- Preserve all locale resources and update all translations together for every new string.
- Acceptance: install/import/launch/exit, editable touch controls, HUD, driver ZIP install, save import/export and all locales.

### Phase 6 — Default switch and cleanup
- Make Rust the default backend only after all gates pass on CI and physical Android hardware.
- Keep a temporary C reference build for bisecting until release validation completes.
- Remove superseded C/C++ project-owned code only after parity, tests and clean-tree audit pass.

## Build and validation policy

- Add Rust formatting, lint and tests (`cargo fmt --check`, `cargo clippy`, `cargo test`) to CI.
- Build Rust for Android `aarch64-linux-android` using the pinned NDK/toolchain.
- Run existing host and APK build workflows after each integration milestone.
- Run `python3 tools/audit_clean_tree.py` before every commit.
- Never commit game binaries/data, generated game code, work/output directories, APKs, shared libraries, signing keys or private device logs.
- Record each migration step, test result, known gap and rollback path in `port/RUST_MIGRATION_LOG.md`.

## Immediate next tasks

1. Create the workspace and ABI crate without changing the current runtime path.
2. Inventory C headers and exported/imported symbols, then add ABI layout tests.
3. Add a CI job for Rust checks and Android cross-compilation.
4. Port a low-risk leaf module first, prove C/Rust parity, then continue by dependency order.
