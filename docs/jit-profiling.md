# Lazy JIT CPU hotspot profiling

The Android launcher enables `FC3_JIT_PROFILE=1` by default for Lazy JIT builds.
Set `FC3_JIT_PROFILE=0` in the launch environment to disable it.

Every 256th guest-function dispatch is timed with `CLOCK_THREAD_CPUTIME_ID`.
At the regular five-second frame-log interval, the profiler prints up to eight
guest VAs with the largest accumulated sampled CPU time:

```
Lazy JIT hot guest functions (1/256 dispatches, inclusive thread CPU time):
JIT hot #1 guest=0x00401234 samples=42 sampled=18.20 ms avg=433.33 us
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
