# FC3 clean-room frame generation implementation

Status: three clean-room compute stages and the host dispatch backend compile in the Android ARM64 build. The reconstruction stage now consumes both motion directions. The backend is still not called by `D3D9SwapChainEx::PresentImage`; there is no runtime frame generation or user-visible toggle yet.

## License boundary
The FC3 port remains MIT. The frame-generation implementation must be authored independently and must not copy SnapFrame source, shader code, or implementation-specific assets. The UI label may say "Snap FrameGen (independent backend)" only after the backend is actually available.

## Pinned rendering path
The Android build prepares DXVK Native at revision `c8dc91fabd00cac11d697ccf07426e798393cd40` through `gfx/dxvk9/prepare.py`. Therefore, editing a generated worktree is not persistent: all DXVK modifications must be applied by a checked patch in that preparation step.

The D3D9 presentation path is `src/d3d9/d3d9_swapchain.cpp`, `D3D9SwapChainEx::PresentImage`:
1. Flush guest D3D9 work.
2. Obtain the current D3D9 back-buffer `DxvkImage` and view.
3. Acquire a WSI image and its acquire/present semaphores.
4. Record the blit into a `DxvkContext` command list.
5. Render the DXVK HUD, signal frame latency, submit, and present.
6. Synchronize latency and rotate guest back buffers.

This is the only appropriate presentation integration point in the current pinned tree. Do not add a second Vulkan device, queue, or loader.

## Implemented foundation (not a runtime feature)
- `gfx/dxvk9/framegen/motion_estimate.comp` estimates 8x8 tile motion using coarse integer search, local refinement, photometric error, and best-vs-second-best uniqueness. Ambiguous/flat blocks are rejected.
- `gfx/dxvk9/framegen/motion_consistency.comp` compares forward and backward tile vectors, rejects out-of-bounds destinations and low-confidence reverse matches, and suppresses vectors that fail a round-trip consistency threshold.
- `gfx/dxvk9/framegen/reconstruct_midpoint.comp` consumes the forward-consistent and backward motion fields separately. It warps each source independently and falls back to the current real frame if either direction is low-confidence.
- `gfx/dxvk9/prepare.py` copies all three shaders into the pinned DXVK shader tree. The existing `shaders.py` step compiles them for Vulkan 1.1 and validates their SPIR-V alongside DXVK shaders.
- `gfx/dxvk9/framegen/framegen_backend.h/.cpp` provides host-side shader creation/registration and `DxvkContext` dispatch methods for motion estimation, forward/backward consistency, and bidirectional midpoint reconstruction. The reconstruction descriptor layout binds the forward-consistent and raw backward fields separately. Resource slots, push-constant layouts, and dispatch dimensions are explicitly described in C++.
- The backend methods are not yet called from `D3D9SwapChainEx::PresentImage`. Frame history, intermediate resource allocation, image format/usage capability checks, scene-cut detection, two-present scheduling, menu setting, and HUD telemetry remain unimplemented. The backend is an integration primitive, not a user-visible runtime feature.

## Required backend design
- Keep all Vulkan ownership with DXVK. Backend resources must use the same `DxvkDevice`, queue, allocator, and command stream.
- Allocate two history images and one generated output image per compatible swap-chain extent/format. Recreate them on swap-chain reset and destroy them only after their submissions retire.
- First validate the source format and usage. The D3D9 back buffer is not guaranteed to have storage-image usage. If the source cannot be sampled safely, bypass generation; never assume the Android WSI image supports storage.
- Build a motion field from luma pyramids using independently authored block matching/refinement, forward/backward consistency, and confidence rejection.
- Reconstruct a midpoint with bidirectional motion compensation. Reject disocclusions, large discontinuities, low-confidence blocks, and scene cuts; use a conservative spatial fallback in rejected regions.
- Record generation and final blit in the same DXVK command stream with explicit image layouts and access transitions.
- Preserve presentation semaphore ordering and frame-latency signaling. Do not submit or wait on the queue independently from the DXVK context.
- Start with 2x only. Feature is opt-in and defaults off. Any unsupported feature, resource allocation failure, shader failure, or device loss bypasses generation and presents the real frame.

## Telemetry required before exposing the setting
Track real input FPS, presented FPS, generated-frame count, bypass count/reason, motion confidence, and GPU generation time. The HUD must not label duplicated or blended frames as generated frames.

## Validation gates
1. Compile the clean-room compute shaders for the Android Vulkan target.
2. Unit-test motion-field consistency and scene-cut rejection on synthetic image pairs.
3. Run a Vulkan offscreen test for supported formats, image barriers, and output validity.
4. Build the APK with FrameGen disabled by default.
5. Device test on Adreno 740 + Turnip Gen8 V37; compare output against FrameGen-off for stability, artifacts, latency, and GPU cost.
6. Test system Vulkan fallback and swap-chain recreation.
7. Only after these gates pass, add the localized launcher setting and HUD toggle.

## Explicit non-goals
- No frame blending marketed as motion-compensated frame generation.
- No hard-coded assumption that all Adreno drivers support storage images for swap-chain surfaces.
- No CPU readback or per-frame `vkDeviceWaitIdle`.
- No 3x/4x mode before 2x is validated.
