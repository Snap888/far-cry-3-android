# DXVK 2.6.2 integration track

Target branch: `DXVK_2.6.2` (created from `mod_2`).

## Pinned upstream

- Project: https://github.com/doitsujin/dxvk
- Version: `v2.6.2`
- Commit: `9d6f54a1ade20d1d27dd421024717a636f3d8c68`
- Android target: `arm64-v8a`, D3D9-only, native Vulkan WSI.
- Keep the existing Android DXVK Native `1.9.2b` path available as a rollback option.

## Integration invariants

1. Never link the 1.9.2b and 2.6.2 object sets into one process image: their DXVK symbols and global state must not collide.
2. The launcher selection must be persisted and applied before the game runtime is loaded.
3. Both backends must use the same selected Vulkan driver loader (System / bundled Turnip / Custom) and the same Android Surface lifecycle.
4. Keep per-backend configuration, logs, and pipeline cache paths separate so A/B test results cannot contaminate one another.
5. Report the selected backend and its exact upstream revision in the diagnostics header and DXVK log.
6. Keep all launcher strings synchronized across values, values-de, values-es, values-fr, values-it and values-ru.

## Build and test

The existing Build mod test APK workflow now also runs for pushes to this branch. It fetches and verifies the official DXVK 2.6.2 source alongside the existing Android-native 1.9.2b source. The current APK target still links 1.9.2b only; the second backend is not yet packaged or selectable.

CI baseline (run 496, commit `623554a`): the ARM64 Lazy JIT APK build and artifact upload both completed successfully. Artifact: `far-cry-3-android-mod-test-496` (4,334,848 bytes; SHA-256 `68c0792be34d5a032bc1c167777b3a1f06b19edb21e20c91ed25310da0ce2316`). This is a baseline APK from the current branch and still contains only the existing 1.9.2b backend; it is not a 2.6.2 test build. The final test build must package both ARM64 runtime variants and verify their ELF dependencies, JNI exports, APK contents, signature/alignment, and startup selection. Device validation will compare startup, first frame, rendering correctness, texture formats, FPS/frame time, Vulkan driver, and crash logs between the two versions.

## Compatibility audit (upstream v2.6.2)

The upstream tag is signed and resolves to commit `9d6f54a1ade20d1d27dd421024717a636f3d8c68`. Its D3D9 entry point remains `Direct3DCreate9`, but its build system and platform layer differ from the existing Android-native 1.9.2b port:

- Upstream v2.6.2 uses Meson source manifests (`src/d3d9/meson.build`, `src/vulkan/meson.build`, `src/wsi/meson.build`), not the existing CMake source globs.
- Upstream's WSI manifest has Win32, SDL2/3 and GLFW implementations; it does not provide the Android WSI implementation used by this port. `gfx/dxvk9/android_wsi.cpp` is written against the older DXVK WSI interfaces and cannot simply be compiled against 2.6.2.
- Upstream `LibraryLoader` resolves `libvulkan.so` through `LoadLibraryA`; the current custom/Turnip injection hook in this port must be adapted to the 2.6.2 loader API.
- Therefore the current static `ac_dxvk9` target cannot be switched to upstream 2.6.2 by changing only a source path. The 2.6.2 WSI and Vulkan-loader adaptation must be implemented and built as a separate shared backend before exposing a working launcher selector. A UI-only selector would be misleading and is intentionally not shipped.

Next implementation boundary: build an isolated `libdxvk262.so` with a 2.6.2-specific Android WSI and injected Vulkan loader, then route D3D9 creation and window lifecycle to the selected backend. Keep 1.9.2b statically linked as the fallback.


## ABI delta found during WSI port review

The v2.6.2 WSI headers are not source-compatible with the existing adapter even beyond the missing Android implementation. The current adapter's `setWindowMode` takes a `const WsiMode*`, while v2.6.2 requires `const WsiMode&`; `leaveFullscreenMode` must accept the additional `restoreCoordinates` argument; `restoreDisplayMode` no longer accepts a monitor; and the new monitor API includes adapter-LUID enumeration and EDID retrieval. Window operations also use the v2.6.2 `createSurface(HWND, PFN_vkGetInstanceProcAddr, VkInstance, VkSurfaceKHR*)` signature rather than the older `Rc<vk::InstanceFn>` form. The Android port must implement these exact contracts (including stable surface/window lifetime and monitor defaults), not just rename includes.

The Vulkan loader has a supported injection seam already: `vk::LibraryLoader(PFN_vkGetInstanceProcAddr)` and `vk::LibraryFn(PFN_vkGetInstanceProcAddr)`. This can accept the launcher's selected loader entry point, so the 2.6.2 port should inject the existing driver-loader pointer instead of patching `LoadLibraryA` or linking another global Vulkan loader. The remaining integration work is to route the runtime's D3D9 factory to the isolated backend and ensure the Android platform extension advertises `VK_KHR_android_surface`.


## WSI registration model (v2.6.2)

The 2.6.2 WSI layer is driver-based, not the older free-function override used by `android_wsi.cpp`. `src/wsi/wsi_platform.cpp` selects a `WsiBootstrap` from a compile-time bootstrap table and requires `DXVK_WSI_DRIVER` to name it on non-Windows platforms. The Android port therefore needs a `WsiDriver` implementation that owns the existing `ANativeWindow` lifecycle, supplies the monitor/window methods, and exports an `AndroidWSI` bootstrap included in the v2.6.2 bootstrap table. The process must set `DXVK_WSI_DRIVER=Android` before DXVK WSI initialization. Merely defining the old `dxvk::wsi` free functions will not register a driver in 2.6.2.

The implementation should keep Android-specific code in a dedicated `wsi/android/` source set and avoid compiling any SDL/GLFW backend into the Android shared object. `getMonitorEdid` can return an empty EDID on Android; `enumMonitors(adapterLUID, ...)` can delegate to the single-display enumerator; `isMinimized`, `isOccluded`, and fullscreen transition hooks need conservative Android-safe implementations. `createSurface` must resolve `vkCreateAndroidSurfaceKHR` through the injected `PFN_vkGetInstanceProcAddr` supplied by DXVK, and must validate the current native-window generation before creating the surface.


## Android WSI implementation and ARM64 build path

A first isolated Android WSI driver now lives at `gfx/dxvk262/android_wsi.cpp`. It implements the v2.6.2 `WsiDriver` contract, registers the `Android` bootstrap, creates `VK_KHR_android_surface` surfaces using the injected instance proc address, and owns an acquired `ANativeWindow` reference with generation-based HWND handles. It exports a separate window/render-size API so it does not collide with the legacy 1.9.2b WSI symbols.

`tools/prepare_dxvk262.py` verifies the exact upstream commit, stages a separate source tree, adds the Android WSI bootstrap to the upstream dispatcher, disables desktop SDL/GLFW WSI for the Android target, and injects the app-selected Vulkan loader proc into `DxvkInstance`. The build image now installs Meson/Ninja, fetches the official DXVK submodules, and the Lazy JIT build script configures an ARM64 Android cross-build with D3D9 only. The expected output is stripped and ABI/symbol-checked as `libdxvk262.so` in the APK's ARM64 JNI library directory.

This is the first backend build integration step, not yet the final launcher-selectable backend: the D3D9 bridge still creates objects through the legacy statically linked entry point, and runtime backend selection plus loader/window dispatch must be completed before DXVK 2.6.2 can be enabled in settings. Build CI is the next compile gate; any upstream/NDK compile errors must be fixed before packaging is considered validated.


## Launcher/runtime dispatch

The launcher now exposes a persisted backend choice (`1.9.2b` by default, `2.6.2` experimental). `MainActivity` passes `AC_DXVK_BACKEND` before starting the native runtime and prints the selection in diagnostics. The D3D9 bridge loads `libdxvk262.so` only when 2.6.2 is selected, resolves its exported factory and Android WSI C ABI, and routes the native window, render-size changes, and window handle to that isolated library. If the requested library or ABI is unavailable, the bridge reports an error and does not silently fall back to 1.9.2b.

The selected Vulkan driver's `vkGetInstanceProcAddr` is exposed by the host and injected into the new DXVK library after driver selection. This preserves custom Turnip/Freedreno loading instead of letting DXVK independently open the system loader. The Android WSI sets `DXVK_WSI_DRIVER=Android` before DXVK instance initialization.

The native launcher now places each backend's logs, default config, and pipeline cache in separate `user/dxvk-1.9.2b/` and `user/dxvk-2.6.2/` directories. The APK stage explicitly checks that both `lib/arm64-v8a/libfc3recomp.so` and `lib/arm64-v8a/libdxvk262.so` are present and validates 16 KB zip alignment.

## Android Vulkan header compatibility

DXVK's D3D9 path still references Win32 external-memory and full-screen-exclusive declarations in shared headers, even though Android does not advertise or use those extensions. The Android preparation patch keeps `VK_USE_PLATFORM_WIN32_KHR` disabled (so no Win32 surface entry points are loaded), then includes the project's Win32 compatibility types and Vulkan's Win32 extension declaration header for compile-time type/constant availability. Runtime extension detection remains driver-reported; unsupported Win32 functionality stays disabled. This avoids inventing Android support for desktop-only extensions.
