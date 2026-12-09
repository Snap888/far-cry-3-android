#!/bin/sh
# Presented frames of the game's surface over N seconds (SurfaceFlinger), median/95th frame time.
#   tools/device_fps.sh [seconds]
cd "$(dirname "$0")/.."
S=${1:-6}
L=$(sh tools/device.sh sh "dumpsys SurfaceFlinger --list | grep -o 'SurfaceView\[ch.plum.acrecomp/ch.plum.acrecomp.MainActivity\](BLAST)#[0-9]*' | head -1" 30000 | tr -d '\r\n')
sh tools/device.sh sh "dumpsys SurfaceFlinger --latency-clear; sleep $S; dumpsys SurfaceFlinger --latency '$L'" 60000 > work/latency.txt
python3 - <<'PY'
rows=[l.split() for l in open('work/latency.txt') if l.strip()]
ts=[int(r[1]) for r in rows[1:] if len(r)==3 and 0<int(r[1])<9e18]
if len(ts)>2:
    span=(ts[-1]-ts[0])/1e9; d=sorted((b-a)/1e6 for a,b in zip(ts,ts[1:]))
    print(f"{(len(ts)-1)/span:.1f} fps over {span:.1f}s; frame time median {d[len(d)//2]:.1f} ms, p95 {d[int(len(d)*0.95)]:.1f} ms, max {d[-1]:.1f} ms; display period {int(rows[0][0])/1e6:.2f} ms")
else: print("no frames", rows[:2])
PY
