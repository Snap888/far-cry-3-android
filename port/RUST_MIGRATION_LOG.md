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

## 2026-12-12 — Optional Rust VM FFI integration

### Added
- Built `fc3-vm` as both an `rlib` and Android-compatible `staticlib`.
- Added C ABI entry points for guest `VirtualAlloc`, `VirtualFree`, `VirtualQuery`, `VirtualProtect`, PE image marking and committed-page snapshots.
- Added a C host backend adapter. Rust owns guest page metadata and serialization; the existing C host mapping still performs `mprotect`, zero-fill and `madvise(MADV_DONTNEED)`.
- Routed existing `tm_vm_*` entry points to Rust only when `FC3_RUST_VM=1` is enabled at CMake configure time. The default build still uses the legacy C implementation.
- Preserved memory-dump diagnostics by taking a single committed-page bitmap snapshot from Rust rather than relying on the legacy C page-state arrays.
- Avoided allocating the legacy C VM metadata tables and mutex in Rust-backend builds.
- Added C/Rust compile-time size checks for the 28-byte `MEMORY_BASIC_INFORMATION` bridge structure.
- Added CI compilation of the Android ARM64 Rust VM static archive and C syntax-checking of the Rust-enabled `mem.c` path against the exact patched pcrecomp headers.
- Added `RUST_VM=1 tools/build_android_so.sh` as the opt-in native build path. Corrected the script output filename to `libfc3recomp.so`, matching `System.loadLibrary("fc3recomp")`.
- Added `tools/check_rust_vm_link.sh`: links the Android ARM64 Rust static archive into a shared object with C host callbacks using the NDK linker and `--no-undefined`.
- Added an FFI round-trip regression test for allocation, query, committed-page bitmap export and release.
- Added `fc3_rust_pe_validate` to the same Android static library. It validates PE32/i386 headers, section/file bounds and directory ranges using `fc3-pe-loader`, and returns the metadata required by the native mapper.
- In Rust VM opt-in builds, the main executable and lifted PE DLLs are now passed through the Rust PE validator before C maps their sections. C still performs mapping, relocations, IAT binding and TLS.
- Corrected PE security-directory handling: directory index 4 is a file offset and is checked against file length, not image RVA bounds.
- Added a mapped-image import parser to `fc3-pe-loader` with bounded descriptor/thunk traversal, bounded DLL/symbol strings, name and ordinal decoding, and IAT range validation.
- Added `fc3_rust_pe_bind_mapped_imports` FFI. Rust enumerates import symbols and IAT addresses; the existing C resolver still resolves shim addresses, reports missing implementations, and writes the IAT.
- In Rust VM opt-in builds, both the main executable and lifted DLLs now use the Rust mapped-image import parser; the legacy C import walker remains the default-build fallback.
- Added a Rust PE32 image mapper that zeroes image gaps/virtual tails and copies headers plus raw-backed section data with checked file and image bounds. Both the main EXE and lifted DLLs use it in Rust VM mode; C mapping remains the default-build fallback.
- Added bounded PE32 HIGHLOW relocation processing and routed lifted DLL relocation application through Rust in Rust VM mode.
- Added TLS directory parsing with checked template/index/callback addresses, a 256-callback limit and required terminator. Rust supplies TLS metadata to C and enumerates callbacks through a C callback after releasing the mapped-image borrow.
- Added a bounded mapped-image export parser for ordinal-only, named, aliased and forwarded exports. The Rust-mode lifted-DLL loader now consumes this export list through a C registration callback instead of walking the PE export tables directly.
- Forwarded exports are detected and reported, but are not yet resolved/registered; ordinary named exports retain the existing AOT/Lazy-JIT registration paths.
- Added an FFI regression test that verifies the C callback receives ordinal-only entries, forwarder strings, and both aliases for a named export.
- Extended the patched-pcrecomp C syntax probe to compile the Rust-enabled loader in both AOT and `AC_LAZY_JIT` configurations.
- Hardened TLS block allocation against reversed template ranges, integer overflow and zero-length memory operations.
- Added cleanup for TLS thread initialization when the per-thread TLS vector allocation fails, avoiding a write through a null guest address.
- Connected `fc3-runtime-core::GuestMemory` to the Rust VM FFI for TLS block initialization: Rust validates the TLS ranges, copies the template, zeroes the requested tail and clears the TLS index. The C guest heap still allocates the per-thread block and TEB vector.
- Fixed a literal escaped newline in `tools/build_android_so.sh` that prevented the opt-in Android Rust build path from running correctly. Added `sh -n` validation to CI.

### Compatibility and safety boundary
- Rust VM and Rust PE loader are experimental and opt-in; default runtime behavior remains C.
- The C guest arena remains the source of the actual 4 GiB host mapping. Rust callbacks must not re-enter `tm_vm_*`; the Rust VM mutex serializes VM metadata operations.
- The C host commit/zero/release callbacks run under the Rust VM lock. They do not acquire a second VM lock.
- No Android APK was built and no on-device game session has exercised the Rust VM backend. CI links the Rust static archive into a probe shared object and compiles the Rust-enabled C loader paths, but the full DXVK/recomp shared library and APK have not yet been built.
- C heap, import symbol resolution/shim registry, TLS block allocation, threads, handles and Win32/FC3 shims remain on their existing C implementations. Rust now validates and maps PE images, applies lifted-DLL base relocations, enumerates imports and validates TLS metadata/callback arrays.
- No user-facing strings were added; localization packages did not need changes.

### Validation
- CI run [#49018935887](https://github.com/Snap888/far-cry-3-android/actions/runs/49018935887) passed: workspace tests (including PE image mapping, relocations, TLS metadata/callbacks, named/ordinal/forwarded export parsing and VM FFI round trips), Android ARM64 checks/builds, NDK shared-object link probe for VM and PE/TLS/export FFI with C callbacks and `--no-undefined`, exact patched C/Rust CPU ABI probe, Rust-enabled C syntax checks of `mem.c` and `loader.c` in AOT and Lazy JIT modes, Android build-script shell syntax validation, and strict Clippy.
- The CMake integration and full `libfc3recomp.so` build with `FC3_RUST_VM=ON` have not yet been run because they require the full DXVK/game recomp build inputs.
- An APK build and on-device gameplay smoke test remain pending.

### Next steps
1. Run the full Android CMake/Ninja build with `RUST_VM=1` and verify the final `libfc3recomp.so` links into the app package.
2. Build an APK with the Rust VM opt-in and test fixed-address image allocation, heap allocations, decommit/recommit zeroing, query/protect, release/reuse, and concurrent guest threads on device.
3. Keep the C fallback until those tests pass; then decide whether to enable Rust VM by default.
4. Implement PE forwarder resolution and port TLS per-thread allocation/TEB vector ownership into Rust while preserving the C shim resolver and missing-import diagnostics.

## 2026-12-13 — PE export forwarder grammar

### Added
- Added a Rust-side parser for PE forwarded-export targets.
- Correctly splits at the final dot, preserving module names that already contain the `.dll` suffix (for example, `OTHER.dll.Func`).
- Supports both named targets and `#ordinal` targets with strict decimal parsing and u16 range checks.
- Rejects empty components, embedded NULs, non-ASCII input, malformed ordinals and ordinal overflow.
- Added unit tests for module suffix handling, named/ordinal forms and malformed inputs.

### Remaining integration work
- This commit parses and validates forwarder strings but does not yet resolve them to loaded-module exports or register aliases in the runtime shim table.
- Runtime resolution must be deferred until dependent lifted modules are mapped, and must avoid confusing native shim addresses, guest data exports and lifted function pointers.

## 2026-12-13 — Named forwarded-export runtime resolution

### Integrated
- Rust PE export enumeration now hands forwarded exports to a bounded C pending-resolution queue instead of discarding them.
- The forwarding DLL receives a shim-registry slot even though the export has no local executable RVA.
- After all lifted DLLs have been mapped and their exports registered, the runtime resolves named forwarders against the target shim registry.
- Resolution copies the target's actual dispatch payload (native shim, lifted recomp entry, or guest data address), rather than treating the forwarder string or export RVA as code.
- Iterative resolution supports chains when an intermediate forwarder becomes available in a later pass.
- Unresolved targets remain explicit missing imports and are logged with source and target names.

### Current limitations
- Forwarding by ordinal (the `#N` form) is parsed and validated in Rust but not yet resolved by the runtime registry, which currently keys exports by name.
- Resolution is bounded to 1024 pending aliases per process.
- This work is integrated only in the Rust PE loader path (`FC3_RUST_VM)); the legacy C export enumerator remains unchanged.

### Ordinal forwarder completion
- Extended the Rust-path C export registry to publish every lifted export under both its public name and `#ordinal` key.
- Forwarded exports are now queued by name and ordinal; `DLL.#N` targets are validated as decimal 1..65535 and resolved through the same registry payload-copy path.
- Ordinal-only exports are also registered, allowing ordinal imports and forwarders to resolve without inventing a code RVA.
- Still requires runtime/game validation with real DLL forwarder chains; the CI C syntax probes cover AOT and Lazy JIT compilation.
- Lifted DLL entry points are now queued and their `DllMain(DLL_PROCESS_ATTACH)` calls run only after all eligible modules have been mapped and forwarded-export aliases have been resolved. This prevents module initialization from calling an alias before the loader's resolution pass.


## 2026-12-13 — Rust-owned static TLS thread lifecycle

### Integrated
- Added a Rust VM TLS ownership registry keyed by guest TEB. Each record tracks the static TLS block and the TEB TLS-vector allocation; duplicate and invalid registrations are rejected.
- Added C ABI register/unregister functions and unit coverage for duplicate registration, successful removal, returned allocation addresses, and repeated removal.
- Moved the TEB `fs:[0x2C]` vector-pointer write/clear into the Rust `GuestMemory` facade with checked range validation and a dedicated boundary test. The Android NDK link probe now includes this FFI symbol.
- The C loader registers allocations after the TLS block and vector are fully initialized. If registration fails, it clears the TEB slot and releases both guest allocations.
- Added a single thread TLS cleanup entry point. In Rust VM mode, Rust returns the owned allocation pair; the existing guest heap releases the actual allocations. The C fallback reads the same TEB layout and releases it directly.
- Guest thread startup now treats static TLS initialization failure as fatal instead of continuing with a partially initialized TEB.
- Guest worker-thread exit now invokes TLS/DLL thread-detach callbacks before releasing its static TLS vector and block.

### Boundaries and validation
- Rust owns the per-TEB TLS allocation association and lifecycle bookkeeping; C still owns guest heap allocation/free and guest callback invocation. This intentionally avoids changing heap semantics during the migration.
- The process/main-thread TLS allocation remains alive for process lifetime. Existing externally attached worker-thread teardown paths still need a matching detach hook.
- Android APK build and on-device multithreaded TLS validation remain pending.
