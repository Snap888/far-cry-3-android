# DXVK and Android WSI performance notes

## Existing DXVK work retained

The Android build uses the pinned DXVK Native 1.9.2b revision recorded in `gfx/dxvk9/prepare.py`. The Android preparation step also installs the persistent Vulkan pipeline cache (`DXVK_STATE_CACHE_PATH`), keyed by Vulkan vendor ID, device ID and pipeline-cache UUID. This reduces repeated pipeline compilation after the first run. Cache loading is guarded by a crash marker and invalid cache data is discarded. Pipeline creation and background `vkGetPipelineCacheData` readback now share the cache mutex: Vulkan requires external host synchronization for access to the same `VkPipelineCache`, so this removes a host-side race that could otherwise cause driver instability while the cache is saved.

The D3D9 swapchain also treats `VK_SUBOPTIMAL_KHR` as a usable present result. Android landscape surfaces can report this status even when presentation is functioning; treating it as fatal would recreate the swapchain and may cause a device-idle wait every frame.

## WSI buffer-geometry optimization

`android_wsi.cpp` now routes Android buffer-size changes through a single locked helper:

- Repeated `resizeWindow` / D3D9 Reset calls with the current extent are no-ops.
- A real render-size change still updates `ANativeWindow` buffer geometry.
- Returning to native resolution restores the default BufferQueue geometry.
- Failed geometry changes do not publish a false cached extent.

This avoids unnecessary BufferQueue reconfiguration, which can trigger swapchain churn and compositor work. It does not change the selected Vulkan present mode or frame pacing. The presenter's speculative next-image acquire now uses a zero timeout; if no image is ready, the normal blocking acquire is deferred until the application requests the next back buffer. This preserves the required acquire-before-render behavior while keeping speculative waiting out of the tail of the previous Present call.

## Selectable Vulkan present mode

The launcher stores `present_mode` as `auto`, `fifo`, or `mailbox` and passes an explicit choice to DXVK as `FC3_PRESENT_MODE` before the guest starts.

- `auto` leaves DXVK's normal D3D9 sync-interval selection unchanged.
- `fifo` requests `VK_PRESENT_MODE_FIFO_KHR`, the Vulkan-guaranteed synchronized mode.
- `mailbox` requests `VK_PRESENT_MODE_MAILBOX_KHR`; if the Android surface does not advertise it, DXVK's presenter falls back to FIFO.

The selected mode is reported in DXVK's existing `Presenter: Actual swap chain properties` log. MAILBOX may replace an older queued present with a newer one. When FrameGen submits a generated midpoint and the real frame in quick succession, the midpoint may therefore be discarded by the presentation engine; use FIFO when validating consistent 2x FrameGen output. The setting is applied when the swapchain is created, so change it before starting or restart the game after changing it.

## Interpreting the current telemetry

The logged `Present ms/frame` is a CPU-side interval around the DXVK present path; it is not a pure measurement of compositor scanout or GPU execution. It can include acquire/present synchronization and waiting for prior work. The presenter now also reports rolling 120-frame averages for blocking acquire, queue-present call, speculative pre-acquire, and FPS-limiter delay (`DXVK WSI avg/120 frames`). These values help identify which CPU-side WSI call contributes to spikes; they do not measure compositor scanout or GPU completion. FrameGen GPU timestamps remain the source for its compute-stage costs. The estimated FrameGen output rate is not a display-refresh measurement.

## Device validation

On the Adreno 740 / Turnip Gen8 V37 device, compare before and after using the same scene and render resolution:

1. Repeated game entry and D3D9 Reset at an unchanged resolution.
2. A real resolution change, then return to native resolution.
3. Several minutes of gameplay with FrameGen off and on.
4. Check for swapchain recreation loops, black frames, tearing, and pacing spikes.

Expected code-level result: redundant buffer-geometry calls are eliminated. Actual FPS or latency gains require measurements on the device; this change does not claim a fixed performance improvement.


## Non-blocking acquire timeout handling

The speculative zero-timeout `vkAcquireNextImageKHR` after Present may legally
return `VK_TIMEOUT` when no image is immediately available. DXVK's presenter
uses `VK_NOT_READY` as its internal sentinel for "acquire on demand"; the
Android patch now normalizes the expected timeout to that sentinel. The next
application acquire then performs the regular blocking wait with its acquire
semaphore. This is a correctness fix for the non-blocking pre-acquire path,
not a forced frame drop or a change to FIFO/MAILBOX selection.


## CPU/GPU bottleneck separation

The five-second frame log measures guest/D3D wall time, Present CPU time, guest-thread CPU time,
machine-lock wait, and file-read time. A Present interval near 0.1 ms with 50+ ms of guest-thread
CPU per frame is evidence of a CPU-side bottleneck, not evidence that the GPU is idle: Vulkan
executes asynchronously and this log does not measure GPU completion. Do not change WSI present
mode or force extra synchronization based on this metric alone. Use identical scenes and render
resolutions when comparing driver versions. Lowering render resolution can reduce GPU load, but
cannot be expected to fix a CPU-bound frame unless GPU time is also material.
