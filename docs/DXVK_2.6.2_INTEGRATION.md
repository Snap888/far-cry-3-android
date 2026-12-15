# DXVK 2.6.2 integration (Android ARM64)

Target branch: `DXVK_2.6.2`, based on `mod_2`.

## Upstream and compatibility

- Upstream: https://github.com/doitsujin/dxvk
- Version: `v2.6.2`
- Pinned commit: `9d6f54a1ade20d1d27dd421024717a636f3d8c68`
- Target: Android `arm64-v8a`, D3D9 only, native Android Vulkan WSI.
- Existing Android DXVK Native `1.9.2b` remains available and is the default backend.

The two implementations are isolated: 1.9.2b remains statically linked into `libfc3recomp.so`; 2.6.2 is built as a separate `libdxvk262.so` so its global symbols/state do not collide with the legacy backend. The 2.6.2 Android WSI and loader bridge are sourced from the shared [DXVK-Android](https://github.com/Snap888/DXVK-Android) repository at immutable revision `8eb26bbec59ab48a1781df5c2200699664b38d00`; FC3 keeps only its game-specific D3D9 adapter.

## Runtime selection

The launcher persists a backend choice (`1.9.2b` or experimental `2.6.2`). `MainActivity` sets `AC_DXVK_BACKEND` before native runtime startup and includes the selected backend in diagnostics.

When 2.6.2 is selected, the D3D9 bridge loads `libdxvk262.so`, resolves `Direct3DCreate9` plus the shared `dxvkAndroid*` C ABI, and forwards the native window, render size and window handle. The WSI retains its own `ANativeWindow` reference and uses a generation-specific opaque HWND token. `createSurface` acquires a temporary window reference and releases the WSI mutex before calling the Vulkan driver, so a driver callback cannot deadlock against window replacement. Missing library/ABI is a hard error; it does not silently fall back to 1.9.2b.

The backend choice is now latched in native state by `ac_d3d9_set_backend` once `nativeStart` begins, after the Vulkan driver has been selected. This is important because Android delivers the initial `surfaceChanged` callback before the launcher's `startGame` path has set `AC_DXVK_BACKEND`. The initial Surface may therefore first be registered with the legacy 1.9.2b WSI. Startup explicitly migrates the retained window into the selected 2.6.2 WSI and releases the legacy WSI's duplicate reference; subsequent attach/detach callbacks use the latched backend rather than re-reading process environment state. Logs now record requested and effective backend values at native startup and at each handoff.

The selected Vulkan driver's `vkGetInstanceProcAddr` is injected into 2.6.2 after System/Turnip/Custom driver selection. The Android WSI bootstrap is selected with `DXVK_WSI_DRIVER=Android`. This is intended to preserve the app's existing custom Turnip/Freedreno loader.

Each backend has separate runtime data:
- `user/dxvk-1.9.2b/`
- `user/dxvk-2.6.2/`

These contain backend-specific logs, default configuration and pipeline cache. Launcher strings are synchronized in `values`, `values-de`, `values-es`, `values-fr`, `values-it` and `values-ru`.

## Build pipeline

`tools/fetch_deps.sh` fetches the pinned upstream DXVK revision, its submodules, and the immutable DXVK-Android WSI source alongside the existing 1.9.2b sources. `tools/prepare_dxvk262.py` verifies both revisions, stages an isolated source tree, adapts the v2.6.2 WSI bootstrap and Vulkan loader injection, exports the shared Android C ABI, and keeps desktop SDL/GLFW WSI out of the Android target.

The Lazy JIT build then:
1. Configures a Meson cross-build for Android ARM64 / API 29 using the NDK.
2. Builds the D3D9-only target `dxvk262_d3d9`.
3. Strips and validates the ARM64 shared library, `Direct3DCreate9`, and all five shared Android WSI/loader exports (`dxvkAndroidSetInstanceProcAddr`, `dxvkAndroidGetInstanceProcAddr`, `dxvkAndroidSetWindow`, `dxvkAndroidGetWindowHandle`, `dxvkAndroidSetRenderSize`).
4. Builds `libfc3recomp.so` with the existing runtime.
5. Packages both libraries in the APK, checks both exact JNI paths, and validates 16 KB zip alignment.

The GitHub Actions workflow runs for pushes to this branch and uploads the test APK plus SHA-256 file. Runtime WSI messages (`setWindow`, `Vulkan loader handoff`, `createSurface begin/end`, `setRenderSize`) are written to Android logcat under `DXVK-Android-WSI`; D3D9 bridge and `Present` traces remain in the FC3 runtime log.

## 2026-12-15 startup-hang log analysis

The supplied log shows that the auto-reset events `0x1C0` and `0x194` are repeatedly signaled and their waits return `WAIT_OBJECT_0`; they are not the observed permanent wait. XAudio2's worker/callback thread is alive, but there are no source voices, submitted buffers or starts (`source=0`, `submit=0`, `start=0`). The AAudio timeout is therefore a secondary symptom until a call path proves otherwise.

The persistent guest thread is TID 4100 at `FC3.dll!0x105A9374`, with `eax=0x102` and `ecx=0xFFFFFFFF`. The watchdog reads `[ESI+0x1F0]=0x182F16F0`; this is **not a Win32 HANDLE**. FC3 maps `binkw32.dll` at `0x18000000`, so the value falls in the Bink guest-module address range. The previous `WD_FC3_WAIT_TARGET` label was misleading and did not establish a wait on that value. There is no matching `FC3_WAIT_INFINITE_BEGIN` for TID 4100, so neither an infinite Win32 wait nor an audio/WSI deadlock has been proven. The next diagnostic build traces actual `WaitForSingleObject`, `WaitForMultipleObjects`, `Sleep`, `SleepEx`, and `SwitchToFiber` calls made while `g_cur_func=0x105A9374`, and records the guest function/object bytes and module-relative address. This distinguishes a real Win32 wait, fiber handoff, polling loop, and Bink callback path without changing wait semantics.

The supplied diagnostic excerpt does not include `FC3_SYNC_*` records. The existing bounded sync trace can be exhausted by earlier startup operations; the targeted watchdog snapshot is independent of that budget. Do not change event signaling or force the wait to succeed based on the current evidence.

## Android Vulkan feature negotiation and diagnostics

The DXVK 2.6.2 preparation step now applies the Android portability policy used by the 1.9.2b path: optional Vulkan features are enabled only when the selected physical device reports support. This covers geometry shaders, sampler mirror clamp, shader demote, cube arrays, depth clamp/bias clamp, non-solid fill, sample-rate shading, clip/cull distances, BC compression, precise occlusion queries, multi-viewport and independent blending. Vertex clip-distance SPIR-V generation is disabled when the feature is unavailable; rasterizer depth clamp is gated in regular and meta pipelines; unsupported wireframe/point fill modes fall back to solid fill.

DXVK Info/Warn/Error messages are mirrored to Android logcat under the `DXVK` tag. Together with the `DXVK-Android-WSI` loader/surface traces and the FC3 D3D9 bridge traces, exported diagnostics can now distinguish compiler/device-feature issues from loader, surface and present failures.

These compatibility changes do not claim that the startup hang is fixed. The build verifies the patched source, Android ARM64 compiler/linker path, the D3D9 export and all five WSI/loader ABI exports. First-frame behavior still requires the device log from the test APK.

## CI validation record

- Run `49326096887` / run number `529`, commit `534d607ea4c8cd9ff222275f32752729a87466d4`: successful ARM64 compile and APK assembly; log confirms the separate 3.4 MB `libdxvk262.so` and 12 MB `libfc3recomp.so` were built. Artifact: `far-cry-3-android-mod-test-529`.
- That run predates the final APK-internal ZIP entry assertions and the last documentation-only commit. It is a successful compile/package checkpoint, not proof that the latest HEAD has passed the final APK assertions.
- Run `49487187055` / run number `592`, commit `91cbb25a690325c4e7417216b68bc7f31e967213`: successful current-head ARM64 APK build; artifact `far-cry-3-android-mod-test-592`, SHA-256 `5f22e99b3b555672fd27e8e6b959431506a3150dd53c581b7ae66b283ff6db81`.
- Run #592 validates compilation and APK packaging for the Surface/backend selection changes; it does not validate device runtime stability.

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


## Shared WSI provenance

The shared source revision passed DXVK-Android native CI run [#42](https://github.com/Snap888/DXVK-Android/actions/runs/49349940390): ARM64 static SDK build, package validation, CMake consumer link, and four WSI contract tests. Runtime validation on a physical device remains pending.

- Repository: `https://github.com/Snap888/DXVK-Android`
- Pinned source revision: `8eb26bbec59ab48a1781df5c2200699664b38d00`
- Source: `android/native/wsi_android.cpp` and `android/native/wsi_android.h`
- Exported bridge: `dxvkAndroidSetInstanceProcAddr`, `dxvkAndroidGetInstanceProcAddr`, `dxvkAndroidSetWindow`, `dxvkAndroidGetWindowHandle`, `dxvkAndroidSetRenderSize`
- The shared WSI is compiled into the isolated 2.6.2 library. The legacy 1.9.2b implementation is unchanged.


## Offline diagnostics capture (no ADB required)

Before starting the game, the launcher starts a bounded background logcat capture into the app's external-files user directory:

- `user/dxvk-wsi.log`: `DXVK-Android-WSI`, `D3D9` and `FC3Recomp` tags, including surface creation, loader handoff and Present begin/end traces.
- `user/dxvk-wsi-previous.log`: previous capture after the active file reaches the 4 MiB rotation threshold.
- The export report also includes the native game process logs (`files/game.log` and `files/game-previous.log`), `fc3recomp.log`, `stderr.log`, crash/stopdump files and a recent logcat snapshot.

No USB debugging, computer or ADB connection is needed. After a freeze and device reboot, launch FC3Recomp again, open the launcher diagnostics and use **Export log**. In the Android document picker, save the generated `farcry3-log-*.txt` report to Downloads and share that single file. The capture is started before `nativeStart` so the first Vulkan/WSI messages are retained. This is diagnostic logging only; it does not itself resolve a driver hang.

## FC3 startup hang: processor-topology API

The DXVK 2.6.2 hang investigation showed that XAudio2's engine callback was advancing
while no source voices had been created. This places the observed stall before the
game starts submitting sound and does not establish audio output as the cause.

The runtime previously returned NULL for dynamic
`GetProcAddress(kernel32.dll, "GetLogicalProcessorInformation")` lookups.
FC3's worker/system-detection threads repeatedly queried this API. The kernel32
shim now implements the 32-bit x86 `SYSTEM_LOGICAL_PROCESSOR_INFORMATION`
buffer contract: the required size is returned through the in/out second
parameter, and four guest processor-core records are returned consistently
with `GetSystemInfo`'s four-processor topology.

Expected runtime evidence on the next test:
- `GetProcAddress(kernel32.dll, GetLogicalProcessorInformation)` resolves nonzero.
- `GetLogicalProcessorInformation ... -> INSUFFICIENT_BUFFER` may appear for the
  normal size-query call, followed by `-> OK` for the populated buffer.
- If the hang persists, the next investigation should follow the caller's
  post-topology path and the unresolved Toolhelp APIs; this shim alone does not
  prove the startup hang is fixed.

## Android surface detach synchronization

The DXVK 1.9.2b device log showed successful D3D9 `Present` calls followed by
an Android `surfaceDestroyed` handoff (`window=0x0`). The JNI path previously
released the bridge's `ANativeWindow` reference immediately after requesting a
pause. The WSI pause flag did not wait for an in-flight `Present`, despite the
Java lifecycle code relying on that behavior.

The bridge now tracks active `Present` calls. Pausing waits up to 750 ms for
the active call count to reach zero; the render thread parks at the next
`Present` boundary while paused. A null-surface handoff repeats this safety
check. If the wait times out, the JNI layer deliberately retains the previous
DXVK-owned `ANativeWindow` reference instead of releasing it while the
swap-chain may still be using it. The next valid surface replaces the retained
reference.

The 1.9.2b WSI remains the reference implementation: it serializes window
replacement and Vulkan surface creation with its window mutex and owns one
reference to the active `ANativeWindow`. The 2.6.2 WSI uses the same ownership
contract but takes a temporary reference under the mutex before calling the
Vulkan driver, then releases it after `vkCreateAndroidSurfaceKHR`; this avoids
holding the global WSI mutex across a driver call. The FC3 bridge now routes
all lifecycle changes to one latched backend and explicitly drops the inactive
backend's reference, rather than allowing both WSI implementations to retain
the same Surface.

The Android activity also records `surfaceCreated`, `surfaceChanged`,
`surfaceDestroyed`, `onPause`, and `onResume` state to the FC3 log. This
distinguishes a real activity/background transition from an unexpected
SurfaceView recreation during gameplay.

This is a lifetime/race fix and diagnostic improvement, not yet proof that
the device-side black screen or hang is resolved. Verify on device with both
DXVK 1.9.2b and 2.6.2. Expected logs include
`pause Present-quiesced=1`, `surfaceDestroyed`, and a later
`surfaceChanged` / `resume Present-quiesced=1` after returning to the app.


## Surface replacement and BufferQueue lock ordering

The Activity now explicitly pauses the render loop around a live `surfaceChanged` handoff (when the game is already running and the Activity is resumed), then resumes only after JNI has registered the replacement window. This covers the Android callback sequence where `surfaceChanged` can deliver a replacement without a preceding `surfaceDestroyed`.

The shared Android WSI also no longer calls `ANativeWindow_setBuffersGeometry` while holding its global window-state mutex. It snapshots the geometry and retains the target `ANativeWindow` under the mutex, releases the mutex before entering Android's BufferQueue/framework path, then drops the temporary reference. This prevents a framework wait from blocking WSI callbacks that need the same mutex. It is a deadlock-risk reduction, not proof that a vendor Vulkan driver cannot hang inside `vkCreateAndroidSurfaceKHR`, `vkQueuePresentKHR`, or `vkDeviceWaitIdle`.


## 2026-12-15 startup stall follow-up

The 2026-12-15 report contains repeated startup attempts. In the 2.6.2 sessions, D3D9 device creation and Android Vulkan surface creation return success, and pixel/vertex shader creation returns success, but the game does not reach its first logged D3D9 Present. The XAudio2 worker callback continues to run with no source voices, so the log does not support audio as the blocking subsystem. The string `26595 precompiled/cached functions` is a cache-count diagnostic, not a JIT program counter or proof that compilation stopped at function 26595; one later launch in the same report maps the image with zero cached functions and reaches the same pre-first-Present stall.

The same report also exposed a separate false timeout in the surface pause barrier. `tm_wsi_pause(1)` required both `g_present_active == 0` and `g_present_parked`. If the render thread was still in game/JIT work and had not reached Present, the second condition could never be acknowledged even though no Present was using the old window. The barrier now waits only for `g_present_active == 0` while holding the same mutex that sets `g_paused`; any subsequent `before_present()` must observe the pause before incrementing the active count. A genuinely stuck in-flight Present still times out safely.

The launcher now enables the existing guest-thread watchdog by default (`TM_WATCHDOG=20,10`), unless explicitly overridden in the launch environment. It records each live guest thread's guest PC/function and register/call-trail state after 20 seconds and every 10 seconds thereafter. This is needed because the supplied trace ends before the first Present and does not identify the guest function or wait primitive responsible for the startup stall. Do not treat the pause-barrier fix as a complete fix for the separate pre-first-Present game startup stall until the watchdog trace identifies and the device test confirms it.


## 2026-12-15 watchdog crash / UI stall correction

The 2026-12-15 12:18 report shows repeated successful DXVK 2.6.2 Android surface creation and successful D3D9 device creation. It does not contain a native `Fatal signal` / tombstone for the final process. It does contain watchdog register dumps followed by Android main-Looper warnings (33.3 s slow dispatch and 8.2 s slow dispatch). The earlier watchdog signal handler called `TM_ERR` directly. That logger takes a pthread mutex and writes through the shared log sink; a signal can interrupt a guest thread while it owns that same mutex, causing a self-deadlock and potentially blocking the UI's native log-tail polling. The watchdog therefore had a diagnostic-path deadlock bug.

The signal handler now only copies six thread-local register values into a fixed-size record and writes it to a nonblocking pipe. A separate logger thread formats and emits the record using the normal runtime logger. No mutex, stdio, Android logging, or guest-memory dereference occurs in the signal handler. If the pipe is full, the snapshot is dropped instead of blocking the inspected guest thread. This correction removes the watchdog's known signal-handler lock inversion; it does not by itself explain or fix the separate DXVK 2.6.2 pre-first-frame stall. The supplied log confirms `vkCreateAndroidSurfaceKHR` returned success, but contains no later Present from the 2.6.2 process.


## FC3.dll INFINITE wait diagnostics

The runtime now records every WaitForSingleObject(handle, INFINITE) call with the
guest caller address, guest thread ID, object kind, and the event's initial signaled
and manual-reset state. It retains the most recent 16 such handles and logs matching
SetEvent and ResetEvent operations. A matching FC3_WAIT_EVENT_SET followed by no
FC3_WAIT_INFINITE_END points to a wakeup/condition-variable problem; no matching
SetEvent indicates that the guest-side producer did not signal the object. This
instrumentation is diagnostic only and does not change wait semantics.

The supplied FC3.dll maps watchdog function 0x105A9374 to an INFINITE wait on the
handle stored at [this + 0x1F0], after clearing [this + 0x09]. Its caller is
0x1058067D (tail jump at 0x10580687). The following code initializes four font
resources, so the wait precedes that initialization. The next runtime log should
identify the actual handle and whether any guest thread signals it.
