# FrameGen motion-search optimization

The motion estimator now uses a three-stage coarse-to-fine search per 8x8 tile:

1. A broad 8-pixel grid covers the configured search window (up to +/-16 px).
2. A 2-pixel grid refines the best coarse candidate.
3. A 1-pixel neighborhood selects the final vector.

At the default +/-16 px radius this evaluates at most 57 candidate offsets per tile,
instead of 89 in the previous uniform 4-pixel coarse grid plus local refinement
(about 36% fewer block-error evaluations). Each candidate still uses the same four
distributed luma samples and the existing confidence/photometric rejection.

This is a compute-work reduction, not a claim of a 36% frame-time or FPS increase.
The coarser first stage can miss a narrow local minimum between its sample points;
device testing must compare motion stability and visual artifacts during fast pans,
thin geometry, foliage, and scene transitions. If those cases regress, the next
iteration should use a configurable search pattern or restore the previous shader.

CPU-submit telemetry measures command recording only. On devices that advertise
timestampComputeAndGraphics, FrameGen now also records Vulkan timestamp pairs around
motion estimation, consistency, midpoint reconstruction, and history copy. Results
are read from a four-frame ring with non-blocking query retrieval; if a result is not
ready, that slot is skipped rather than waiting for the GPU. The log labels these
values "GPU-time us/frame (async)" and reports only completed samples. Unsupported
timestamp queries leave FrameGen operational and retain CPU-submit telemetry.

GPU timestamps measure execution on the Vulkan queue, not compositor scanout or
actual display refresh. The estimated output FPS remains a reconstruction-rate
estimate and must not be presented as measured display FPS.
