# Lazy JIT CPU hotspot profiling

Profiling is opt-in so normal gameplay does not pay the per-dispatch TLS counter cost.
Set `FC3_JIT_PROFILE=1` in the launch environment to enable hotspot reports; leave it unset for performance testing.

Every 256th guest-function dispatch is timed with `CLOCK_THREAD_CPUTIME_ID`.
At the regular five-second frame-log interval, the profiler prints up to eight
guest VAs with the largest accumulated sampled CPU time. Each hot entry also includes its loaded DLL name and RVA (when available), plus the first 16 bytes at the guest entry for disassembly:

```
Lazy JIT hot guest functions (1/256 dispatches, inclusive thread CPU time):
JIT hot #1 guest=0x105B37ED module=fc3.dll+0x005B37ED samples=1 sampled=27.30 ms avg=27300.10 us bytes=55 8B EC ...
```

These are sampled, inclusive timings: if a guest function calls another guest
function through the Lazy JIT dispatcher, the caller's interval includes that
nested work. Do not sum the reported times. Use the highest-cost VAs to locate
candidate call chains in the matching lifted/decode output, then optimize and
compare the same in-game scene with profiling disabled.

The sampler is thread-local, uses a fixed 256-entry table, and performs timing
only once per 256 guest dispatches. If the log says there are no samples on the
Present thread, the render Present callback is running on a different host
thread from the JIT execution thread; collect the profile on the owning thread
before drawing conclusions.


The module/RVA and entry bytes let the hot address be matched to the exact loaded PE32 image and independently disassembled without guessing which DLL owns the VA. The byte dump is diagnostic only; it does not copy or store the game image.


## Dispatch-path overhead reduction

The profiler enable flag is resolved once at each `run_loop` entry and passed to the dispatch wrapper. The normal (profiling-disabled) path no longer performs a `OnceLock` read for every guest-function dispatch. Profiling remains opt-in and keeps the same 1/256 sampling behavior when enabled. This is a small host-side dispatch optimization; its FPS impact must be measured on-device with the same scene.


## Cross-thread CPU hotspot profiling (0.1.14)

The Lazy-JIT sampler now aggregates its 1-in-256 guest-function samples across all
host threads. This avoids losing render/game-thread samples when the periodic frame
diagnostics are emitted by a different thread. The fixed 4096-entry atomic table is
allocated only when profiling is enabled; normal gameplay keeps the existing
unprofiled dispatch path.

Set `FC3_JIT_PROFILE=1` before starting the game to enable it. Every five seconds,
the frame diagnostics report the highest sampled guest functions. Values are
inclusive host-thread CPU time and should be compared by sample count and average
time, not summed as independent exclusive costs.

The D3D9 bridge also has an independent sampled method profiler. Set
`AC_D3D_PROFILE=1` before starting the game; it samples one in 64 COM dispatches
using `CLOCK_THREAD_CPUTIME_ID` and reports the busiest `kind/method` pairs
alongside the normal frame telemetry. It is disabled by default. These timings
include the host-side bridge and DXVK submission path for the sampled call, but
do not measure asynchronous GPU execution.

For a clean baseline, collect at least 30 seconds in the same repeatable scene
with both options disabled, then repeat with profiling enabled. Profiling results
are diagnostic and carry sampling overhead; do not compare their FPS directly
against an unprofiled run.


## D3D9 hot-call lock reduction (0.1.15)

The Lazy-JIT build does not use the generated-code register ABI, so its D3D9
COM thunks previously took a bridge-wide mutex around every COM dispatch. The
bridge now records the `D3DCREATE_MULTITHREADED` flag from successful device
creation. When that flag is present, only the device-only hot methods
`SetRenderState` (57), `DrawPrimitive` (81), and `DrawIndexedPrimitive` (82)
bypass the bridge-wide mutex. These methods do not access or mutate the bridge's
COM wrapper maps/refcounts; DXVK's multithreaded D3D9 device owns synchronization
for concurrent device calls. All other COM methods, including resource lifetime
and wrapper-map operations, retain the existing mutex. Devices not created with
`D3DCREATE_MULTITHREADED` retain the original fully locked path.

This is a conditional lock-elision optimization, not a claim of a measured FPS
gain. The device log reports whether the multithreaded flag was actually set.
Compare the same scene and inspect CPU time and D3D9 profile output before
considering broader lock removal.


## D3D9 serialized hot-call fast path (0.1.18)

The FC3 log showed a successful D3D9 device created without
`D3DCREATE_MULTITHREADED` (behavior flags `0x42`). Under the D3D9 threading
contract, callers must serialize device calls in this mode. When the flag is
present, the DXVK multithreaded device synchronizes concurrent calls itself.
For both modes, the bridge now bypasses its wrapper-map mutex only for the
cached device's `SetRenderState` (57), `DrawPrimitive` (81), and
`DrawIndexedPrimitive` (82), which do not touch wrapper maps or refcounts.
Resource creation, wrapper lookup, reference counting, Reset, and all other
COM methods remain on the original locked path.

This removes one redundant bridge lock from the most frequent device methods.
The log's measured bridge-lock time was below 1 ms per frame, so this change
is expected to be a modest CPU reduction, not an explanation for the full
40–50 ms game-thread cost. FPS improvement must be measured on-device.
