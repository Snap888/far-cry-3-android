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
