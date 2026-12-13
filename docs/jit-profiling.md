# Lazy JIT CPU hotspot profiling

Profiling is opt-in so normal gameplay does not pay the per-dispatch TLS counter cost.
Set `FC3_JIT_PROFILE=1` in the launch environment to enable hotspot reports; leave it unset for performance testing.

Every 1024th guest-function dispatch is timed with `CLOCK_THREAD_CPUTIME_ID`.
At the regular five-second frame-log interval, the profiler prints up to eight
guest VAs with the largest accumulated sampled CPU time. Each hot entry also includes its loaded DLL name and RVA (when available), plus the first 16 bytes at the guest entry for disassembly:

```
Lazy JIT hot guest functions (1/1024 dispatches, inclusive thread CPU time):
JIT hot #1 guest=0x105B37ED module=fc3.dll+0x005B37ED samples=1 sampled=27.30 ms avg=27300.10 us bytes=55 8B EC ...
```

These are sampled, inclusive timings: if a guest function calls another guest
function through the Lazy JIT dispatcher, the caller's interval includes that
nested work. Do not sum the reported times. Use the highest-cost VAs to locate
candidate call chains in the matching lifted/decode output, then optimize and
compare the same in-game scene with profiling disabled.

The sampler is thread-local, uses a fixed 256-entry table, and performs timing
only once per 1024 guest dispatches. If the log says there are no samples on the
Present thread, the render Present callback is running on a different host
thread from the JIT execution thread; collect the profile on the owning thread
before drawing conclusions.


The module/RVA and entry bytes let the hot address be matched to the exact loaded PE32 image and independently disassembled without guessing which DLL owns the VA. The byte dump is diagnostic only; it does not copy or store the game image.


## Dispatch-path overhead reduction

The profiler enable flag is resolved once at each `run_loop` entry and passed to the dispatch wrapper. The normal (profiling-disabled) path no longer performs a `OnceLock` read for every guest-function dispatch. Profiling remains opt-in and keeps the same 1/1024 sampling behavior when enabled. This is a small host-side dispatch optimization; its FPS impact must be measured on-device with the same scene.


## Cross-thread CPU hotspot profiling (0.1.14)

The Lazy-JIT sampler now aggregates its 1-in-1024 guest-function samples across all
host threads. This avoids losing render/game-thread samples when the periodic frame
diagnostics are emitted by a different thread. The fixed 4096-entry atomic table is
allocated only when profiling is enabled; normal gameplay keeps the existing
unprofiled dispatch path.

Set `FC3_JIT_PROFILE=1` before starting the game to enable it. Every five seconds,
the frame diagnostics report the highest sampled guest functions. Values are
inclusive host-thread CPU time and should be compared by sample count and average
time, not summed as independent exclusive costs.

The D3D9 bridge also has an independent sampled method profiler. Set
`AC_D3D_PROFILE=1` before starting the game; it samples one in 256 COM dispatches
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



## D3D9 device threading guard (0.1.18 investigation)

The updated FC3 log reports a successful device creation with behavior flags
`0x42`, without `D3DCREATE_MULTITHREADED`. The existing bridge lock elision
therefore remains disabled for this device. This is intentional: the
multithreaded flag is what makes D3D9 API calls thread-safe; Microsoft documents
that enabling it adds synchronization overhead. Do not remove the bridge lock
for a non-multithreaded device until call-thread ownership and serialization
have been proven. The current log contains D3D9 activity on more than one host
thread, so the safe optimization boundary has not yet been established.


## D3D9 redundant-state suppression (0.1.19)

The FC3 trace shows the hottest D3D9 device calls are SetSamplerState (69),
SetVertexShaderConstantF (94), SetPixelShaderConstantF (109), SetTexture (65),
and SetRenderState (57). The bridge now shadows render states, sampler states,
and float shader constants. If a write is bit-identical to the current cached
value, the native DXVK call is skipped. Cache entries are updated only after
successful native calls.

The shadow is bypassed while BeginStateBlock/EndStateBlock recording is active.
It is invalidated after successful EndStateBlock, state-block Apply, and device
Reset/CreateDevice. Float constants are compared bitwise (16 bytes per register),
preserving NaN payloads and signed zero. Invalid/out-of-range constant writes
fall back to the original D3D9 call.

The bridge logs per-interval skipped-call counts for render states, sampler
states, vertex constants, and pixel constants. These counters show whether the
game actually repeats state writes enough for the cache to help. SetTexture
remains untouched because it requires resource-wrapper lookup and lifetime
validation. Draw calls retain the existing safe fast path only when the device
was created with D3DCREATE_MULTITHREADED.


## D3D9 texture and vertex-stream state suppression (0.1.20)

The follow-up profile still shows SetTexture (device method 65) and SetStreamSource
(method 100) among the frequent D3D9 calls. The bridge now compares the native
resource pointer for each texture stage and the buffer/offset/stride tuple for
each vertex stream. Identical writes are skipped only after a prior successful
native call.

The cache stores non-owning pointers: the D3D9 device itself retains the bound
resource reference. Entries are invalidated on the same reset and state-block
boundaries as the other device-state caches. While state-block recording is
active, calls always go through to D3D9 and are not cached. Invalid stage/stream
indices also fall through to the native API. New per-interval counters report
texture and stream skips separately.

This reduces redundant D3D9 API forwarding only; it does not optimize the
game-thread hotspots inside FC3.dll and must be validated on-device.


## Bulk shader-constant cache comparison (0.1.21)

The float-constant shadow now validates a contiguous register range once and
compares/copies the full byte range in one operation. The previous implementation
performed a separate 16-byte comparison and copy for every register. The new
path preserves bitwise equality semantics, including signed zero and NaN payloads,
and updates the shadow only after a successful native D3D9 call. Out-of-range,
empty, null, or state-block-recording calls still use the original native path.


## Batched D3D9 cache-hit telemetry (0.1.22)

The state-cache hit counters now accumulate in thread-local counters and are
merged into the global diagnostic totals in batches of 1024 hits. The periodic
stats read also flushes the calling thread's pending counts. This avoids an
atomic read-modify-write on every redundant state call while preserving the
per-interval counters. A thread that exits before a batch flush can leave at
most 1023 unreported hits per counter.

## Vulkan WSI telemetry forwarding (0.1.22)

The DXVK presenter continues to write its 120-frame WSI timing sample to the
DXVK logger and now mirrors the same low-frequency sample through the runtime
log bridge. This makes acquire, queue-present, pre-acquire, and FPS-limiter
timings visible in `fc3recomp.log.txt`; it does not change the present path or
the measured Vulkan operations.


### JIT dispatch table sizing

The lock-free guest-code table uses 1,048,576 16-byte slots (16 MiB per table). Its multiplicative hash selects 20 bits (`>> 12`), matching `CACHE_MASK`. Inline generated guest calls use the same hash and mask as `CodeTable::get`; keeping the table sparse raises the chance that a compiled callee is found in probe 0 and avoids the cold C/Rust lookup path. The main and EH-body tables together reserve about 32 MiB.
