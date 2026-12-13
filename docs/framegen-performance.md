# FrameGen motion-search optimization

The current estimator uses an adaptive coarse-to-fine search per 8x8 tile:

1. A four-sample zero-motion test rejects unchanged tiles immediately.
2. A 17-candidate sparse radial search covers the configured +/-16 px window.
3. Ambiguous or high-error sparse matches fall back to the complete 8 px grid.
4. A four-pixel refinement and, when the match is plausible, pixel-level refinement
   select the final vector.

The sparse pass samples quarter-radius and half-radius rings (4 px and 8 px at
the current 16 px search radius). This prioritizes common small camera/object
motion; larger or ambiguous motion retains the dense fallback. A tile whose
error remains above 0.18 after the four-pixel refinement is
written with zero confidence and skips the final eight pixel-level probes. Such a
tile would be rejected by the reconstruction confidence gate; this avoids spending
more search work on a match that is still photometrically unusable. The tradeoff is
that a very narrow valid minimum discoverable only by pixel-level refinement will
not be recovered in these high-error regions.

This is a compute-work reduction, not a claim of a matching frame-time or FPS gain.
Device testing must compare vector stability and ghosting during fast pans, thin
geometry, foliage, disocclusion, animated objects, and abrupt lighting changes.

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


## Motion-estimation GPU optimization

The next search revision keeps the broad 8 px grid over the +/-16 px window,
but ranks those 25 candidates with two luma samples rather than four. It then
uses eight 4 px refinement candidates and eight pixel-level candidates, both
with the full four-sample error. A tile with a near-exact zero-motion match
(error below 0.0025) skips both refinement passes.

The maximum candidate count is now 41 per tile and direction (25 + 8 + 8),
down from 57. Broad-stage texture samples fall from 100 to 50 per direction;
fine-stage samples remain unchanged. Static tiles can skip the 16 fine
candidates entirely. This is a deliberate speed/accuracy tradeoff: two-sample
coarse ranking can choose a different basin in repetitive textures, and the
static shortcut is only appropriate for near-identical zero-motion tiles.
Validate fast pans, foliage, thin geometry, and scene transitions on device.


## Early static-tile rejection

A four-sample zero-motion check now runs before the broad search. Tiles whose
mean luma difference is below 0.0015 immediately emit a high-confidence zero
vector and skip all 25 broad candidates plus both refinement passes. Moving or
visually changing tiles continue through the existing coarse-to-fine search.
This adds four luma samples to non-static tiles, so its benefit depends on the
fraction of the frame that remains unchanged; camera pans and animated foliage
may reduce the gain. The confidence shortcut is intentionally conservative
and must be checked for ghosting around moving objects and lighting changes.

## Confidence-gated sparse motion search

The broad motion-search pass now starts with 17 radial candidates: zero motion,
eight directions at quarter radius, and eight directions at half radius. At the
current 16 px search radius these are 4 px and 8 px offsets. This spends the same
17 coarse candidates on more common small/medium motion; larger motion can still
trigger the dense +/-16 px fallback.
The estimator computes a runner-up separation score and falls back to the original
full 8 px grid whenever the sparse result has mean luma error above 0.035 or
uniqueness below 0.12. Refinement and final confidence rejection remain unchanged.

This is deliberately adaptive rather than a fixed quality reduction: clear matches
use the sparse path, while ambiguous, high-error, or repetitive regions pay for the
dense search. The thresholds are initial conservative tuning values, not universal
optima. Validate on device with static scenes, slow and fast pans, foliage, thin
geometry, repetitive textures, animated objects, and abrupt lighting changes.
Compare GPU motion time as well as ghosting and vector stability. If the dense
fallback triggers on most tiles, the optimization may provide little benefit; if
it rarely triggers but produces artifacts, lower the uniqueness threshold or
raise the photometric threshold to invoke dense search more often.


## Verified exact-motion fast path

After the 17-candidate sparse radial pass, a near-exact and unambiguous result
(error below 0.0015, runner-up uniqueness above 0.20) is now checked with the
full four-point block metric. If that independent validation also remains below
0.0015, the vector is emitted immediately and both dense fallback and local
refinement are skipped. Forward/backward consistency still runs afterward, so
the fast path does not bypass temporal consistency validation.

This path primarily targets exact sparse-ring motion vectors (4 px and 8 px at
the current search radius). It does not help arbitrary subpixel motion,
and the extra four-point verification is paid only by candidates that already
look near-exact. Validate repetitive textures and thin moving geometry for
false confident matches; the forward/backward check is an additional safeguard,
not a substitute for visual testing.


## Directional GPU timing and Vulkan WSI acquire

FrameGen GPU timestamps now bracket the forward and backward motion-estimation
dispatches separately. The existing aggregate motion timing remains the sum of
both passes, so existing diagnostics retain their meaning. A rolling log line
reports average GPU milliseconds for forward, backward, consistency,
reconstruction, and history-copy stages over 120 completed timestamp samples.
Query retrieval remains asynchronous and never waits for the GPU.

The Android Vulkan presenter uses a zero-timeout speculative acquire after
Present to avoid extending the previous frame's Present call. Vulkan permits
that call to return either `VK_TIMEOUT` or `VK_NOT_READY` when no image is
immediately available. The presenter uses `VK_NOT_READY` internally as its
retry sentinel; normalize `VK_TIMEOUT` to that sentinel so the next normal
application acquire performs the required blocking wait. This avoids
mistaking an expected non-blocking miss for a swapchain acquisition failure.


## Reuse coarse reference samples

The coarse estimator now fetches its two previous-frame reference luma values
once per tile and reuses them across radial and dense candidate evaluation.
Candidate positions still fetch the corresponding current-frame samples, and
the same two-point error metric and bounds checks are retained. This removes
repeated reads of identical source texels as the candidate count grows, without
reducing the search radius, sample count, confidence thresholds, or fallback
behavior. The expected benefit is lower texture-read pressure in the motion
search; the actual gain depends on the GPU cache and the number of candidates
visited and must be measured on the Adreno device.


## Fuse motion consistency into reconstruction

The midpoint reconstruction shader now performs the same forward/backward
round-trip check inline. This removes the standalone consistency compute dispatch
and its full-size intermediate motion buffer. The round-trip limit (2.5 px),
minimum confidence (0.05), reverse-tile mapping, and fallback to the current frame
remain in place. GPU timing now reports four stages: forward motion, backward
motion, reconstruction (including consistency), and history copy. This removes
one dispatch and one device-local motion buffer per FrameGen swap chain; actual
frame-time savings depend on the GPU and scene and require device measurement.
