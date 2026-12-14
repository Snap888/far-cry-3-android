# DXVK 2.6.2 integration (Android ARM64)

Target branch: `DXVK_2.6.2`, based on `mod_2`.

## Upstream and compatibility

- Upstream: https://github.com/doitsujin/dxvk
- Version: `v2.6.2`
- Pinned commit: `9d6f54a1ade20d1d27dd421024717a636f3d8c68`
- Target: Android `arm64-v8a`, D3D9 only, native Android Vulkan WSI.
- Existing Android DXVK Native `1.9.2b` remains available and is the default backend.

The two implementations are isolated: 1.9.2b remains statically linked into `libfc3recomp.so`; 2.6.2 is built as a separate `libdxvk262.so` so its global symbols/state do not collide with the legacy backend.

## Runtime selection

The launcher persists a backend choice (`1.9.2b` or experimental `2.6.2`). `MainActivity` sets `AC_DXVK_BACKEND` before native runtime startup and includes the selected backend in diagnostics.

When 2.6.2 is selected, the D3D9 bridge loads `libdxvk262.so`, resolves the separate factory and Android WSI ABI, and forwards the native window, render size and window handle. Missing library/ABI is a hard error; it does not silently fall back to 1.9.2b.

The selected Vulkan driver's `vkGetInstanceProcAddr` is injected into 2.6.2 after System/Turnip/Custom driver selection. The Android WSI bootstrap is selected with `DXVK_WSI_DRIVER=Android`. This is intended to preserve the app's existing custom Turnip/Freedreno loader.

Each backend has separate runtime data:
- `user/dxvk-1.9.2b/`
- `user/dxvk-2.6.2/`

These contain backend-specific logs, default configuration and pipeline cache. Launcher strings are synchronized in `values`, `values-de`, `values-es`, `values-fr`, `values-it` and `values-ru`.

## Build pipeline

`tools/fetch_deps.sh` fetches the pinned upstream DXVK revision and its submodules alongside the existing 1.9.2b sources. `tools/prepare_dxvk262.py` stages an isolated source tree, adapts the v2.6.2 WSI bootstrap and Vulkan loader injection, and keeps desktop SDL/GLFW WSI out of the Android target.

The Lazy JIT build then:
1. Configures a Meson cross-build for Android ARM64 / API 29 using the NDK.
2. Builds the D3D9-only target `dxvk262_d3d9`.
3. Strips and validates the ARM64 shared library and `Direct3DCreate9` export.
4. Builds `libfc3recomp.so` with the existing runtime.
5. Packages both libraries in the APK, checks both exact JNI paths, and validates 16 KB zip alignment.

The GitHub Actions workflow runs for pushes to this branch and uploads the test APK plus SHA-256 file.

## CI validation record

- Run `49326096887` / run number `529`, commit `534d607ea4c8cd9ff222275f32752729a87466d4`: successful ARM64 compile and APK assembly; log confirms the separate 3.4 MB `libdxvk262.so` and 12 MB `libfc3recomp.so` were built. Artifact: `far-cry-3-android-mod-test-529`.
- That run predates the final APK-internal ZIP entry assertions and the last documentation-only commit. It is a successful compile/package checkpoint, not proof that the latest HEAD has passed the final APK assertions.
- A fresh build of the current branch head is required to validate the final APK's exact JNI entries and 16 KB alignment.

## Android Vulkan header note

Shared DXVK D3D9 headers reference Win32 external-memory and full-screen-exclusive declarations. The Android preparation patch keeps `VK_USE_PLATFORM_WIN32_KHR` disabled (no Win32 WSI entry points), while including compatibility declarations needed to compile shared code. Runtime extension availability remains determined by the actual Vulkan driver; this does not claim Android support for desktop-only Win32 functionality.

## Device validation still required

A successful cross-build does not prove the backend works on a device. Test 1.9.2b and 2.6.2 independently on Android ARM64, including:
- startup and first frame;
- surface recreation / pause-resume;
- custom Turnip and system Vulkan loader selection;
- texture formats, shaders and rendering correctness;
- FPS and frame-time stability;
- DXVK log, Vulkan driver identity and crash behavior.

Keep 1.9.2b selected unless 2.6.2 passes device testing. The 2.6.2 option is experimental.
