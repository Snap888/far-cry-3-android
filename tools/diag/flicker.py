#!/usr/bin/env python3
"""Find flicker in a frame sequence: pixels whose brightness jumps and comes back (A,B,A) between
consecutive frames. usage: flicker.py <frames_dir> <out_prefix>
Writes <out_prefix>-heat.png (where it flickers) and prints the frames with the most reversals."""
import glob, subprocess, sys
d, out = sys.argv[1], sys.argv[2]
fs = sorted(glob.glob(d + '/*.png'))
W, H = 240, 135
def load(p): return subprocess.run(['magick', p, '-resize', f'{W}x{H}!', '-colorspace', 'gray', 'gray:-'], capture_output=True).stdout
F = [load(p) for p in fs]
heat = [0] * (W * H); per = []
for i in range(1, len(F) - 1):
    a, b, c = F[i - 1], F[i], F[i + 1]; n = 0
    for k in range(W * H):
        d1 = b[k] - a[k]; d2 = c[k] - b[k]
        if abs(d1) > 20 and abs(d2) > 20 and (d1 > 0) != (d2 > 0): heat[k] += 1; n += 1
    per.append((n, i))
print('frames', len(F), 'pixels flickering >=3 times:', sum(1 for v in heat if v >= 3))
print('frames with most reversals (count, index):', sorted(per, reverse=True)[:8])
open(out + '-heat.gray', 'wb').write(bytes(min(255, v * 25) for v in heat))
subprocess.run(['magick', '-size', f'{W}x{H}', '-depth', '8', f'gray:{out}-heat.gray', '-resize', '960x540', out + '-heat.png'])
