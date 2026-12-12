# FC3 clean-room frame generation implementation

Status: experimental 2x runtime integration is present on branch `mod_3`. Android Lazy JIT APK and Vulkan 1.1 shader validation pass. Tester diagnostics on Adreno 740 + Turnip Gen8 V37 reported `state=ACTIVE`, 1,664 generated frames from 1,665 attempts, one priming frame, and zero unsupported events. This confirms the reconstruction path is being submitted successfully; it does not prove physical display scanout rate or visual quality.

## License boundary

The FC3 port remains MIT. The frame-generation implementation is independently authored; it must not copy SnapFrame source, shader code, or implementation-specific assets. The launcher setting is labelled "Frame generation" and is off by default.

## Pinned rendering path

The Android build prepares DXVK Native revision `c8dc91fabd00cac11d697ccf07426e798393cd40` through `gfx/dxvk9/prepare.py`. All persistent DXVK modifications are applied by checked replacements in that script.

The integration is attached to `D3D9SwapChainEx::PresentImage`:
1. Flush guest D3D9 work and obtain the current backbuffer image and view.
2. When `FC3_FRAMEGEN=1` and `SyncInterval <= 1`, initialize history on the first real frame. No synthetic frame is presented until history is valid.
3. On subsequent frames, record motion estimation, forward/backward consistency, midpoint reconstruction, and history update on the existing DXVK context.
4. Present the generated midpoint, then present the current real frame. If generation cannot be prepared, present only the real frame.
5. Keep WSI acquire/present semaphores and frame-latency signaling on the existing DXVK path. No second Vulkan device or queue is created.
6. Reset persistent FrameGen resources when the D3D9 swap chain is reset.

## Implemented stages and runtime

- `motion_estimate.comp`: independently authored 8x8 tile motion estimation with coarse search, local refinement, photometric error, and best-vs-second-best uniqueness rejection.
- `motion_consistency.comp`: forward/backward round-trip consistency, destination bounds checks, and confidence rejection.
- `reconstruct_midpoint.comp`: bidirectional midpoint warping. Low-confidence areas conservatively fall back to the current real frame.
- `framegen_backend.h/.cpp`: shader registration, descriptor layouts, push constants, and dispatch through `DxvkContext`.
- `framegen_runtime.h/.cpp`: persistent history/output images, motion buffers, format/usage capability checks, first-frame priming, history update, and resource reset.
- `prepare.py`: checked integration into the pinned D3D9 swap chain, including two-present scheduling and Reset cleanup.
- The runtime latches unsupported configurations until swap-chain reset. Partial allocations are released when a later resource allocation or capability check fails.
- Launcher setting `Frame generation: Off | 2x (experimental)` is present in English, German, Spanish, French, Italian, and Russian. The setting is applied on the next game launch and defaults to Off.

## Known limitations — do not treat as production-ready

- Motion estimation is block-based; it is not a learned optical-flow model. Thin geometry, particles, foliage, HUD elements, disocclusion, fast camera motion, and scene cuts may produce artifacts.
- Confidence rejection provides a conservative fallback, but a dedicated robust scene-cut detector and temporal occlusion repair are not implemented.
- Generated-frame counters and state are reported in runtime diagnostics. `estimated-output` is source Present FPS plus successful reconstruction count per second; it is an estimate, not measured display scanout FPS.
- `FrameGen CPU-submit us/frame` reports CPU time spent recording DXVK commands for motion estimation (both directions), consistency, reconstruction, history copy, and total. These are not GPU execution timings and must not be used as a proxy for shader duration. GPU timestamp-query instrumentation is still required to isolate actual GPU stage costs.
- The generated output is RGBA8. Source format support is capability-checked, but format/color-space differences need device validation.
- The feature may cost more GPU time than it saves in perceived smoothness at high render resolutions. There is no performance claim.
- Device-loss recovery and all WSI/swap-chain recreation paths need real-device validation.

## Validation

Completed:
1. All three compute shaders compile for Vulkan 1.1 and pass SPIR-V validation.
2. Android Lazy JIT APK build passes with the integration enabled in source but disabled by default at runtime.
3. The checked DXVK preparation script and D3D9 integration compile in the Android build.

Still required:
1. Synthetic-image tests for known translations, flat/ambiguous blocks, scene cuts, disocclusion, and border tiles.
2. Vulkan offscreen tests for supported source formats, synchronization/layout transitions, and generated output correctness.
3. Device testing on Adreno 740 + Turnip: Off vs 2x, image artifacts, stability, latency, GPU cost, and thermal behavior.
4. Test system Vulkan fallback and swap-chain Reset/resize/resume paths.
5. Add Vulkan GPU timestamp-query instrumentation for per-stage execution time, with a non-blocking multi-frame readback strategy; do not insert per-frame queue/device idle waits.
6. Validate physical display cadence with external/Android frame-timeline measurements and assess artifacts during camera/object motion.

## Explicit non-goals

- Do not market frame blending or duplicate frames as motion-compensated generated frames.
- Do not assume the WSI swap-chain image supports storage-image access.
- Do not add CPU readback, per-frame `vkDeviceWaitIdle`, or a second Vulkan queue.
- Do not add 3x/4x until 2x has passed device validation.
