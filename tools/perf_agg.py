"""Aggregate simpleperf samples (report --sort dso,vaddr_in_file) by function, using the
symbols of the unstripped libacrecomp.so (work/syms.txt from llvm-nm -n -C).
usage: perf_agg.py <vaddr report> [top=40]
Prints the share per category and the hottest functions."""
import sys, bisect, re, collections
rep = sys.argv[1]; top = int(sys.argv[2]) if len(sys.argv) > 2 else 40
addrs, names = [], []
for l in open('work/syms.txt', errors='replace'):
    p = l.rstrip('\n').split(' ', 2)
    if len(p) == 3: addrs.append(int(p[0], 16)); names.append(p[2])
fn = collections.Counter(); cat = collections.Counter(); total = 0
def category(dso, name):
    if 'libacrecomp' not in dso: return 'kernel' if 'kernel' in dso else 'adreno driver' if 'adreno' in dso else 'libc/libm' if 'bionic' in dso else 'other libs'
    if re.match(r'(sub_|extra_sub_)[0-9A-F]{8}', name): return 'lifted game code'
    if re.match(r'bk_', name): return 'lifted DLL code'
    if name.startswith('dxvk::') or 'dxvk' in name or name.startswith('D3D9') or 'Dxso' in name or 'Dxvk' in name: return 'DXVK'
    if name.startswith(('d3d9_', 'dev_', 'res_', 'bridge_')): return 'D3D9 bridge'
    if name.startswith(('shim_', 'tm_', 'ac_', 'recomp_', 'cs_', 'lookup', 'disp_', 'guest_')): return 'runtime (shims, dispatch, locks)'
    return 'other (libacrecomp)'
for l in open(rep, errors='replace'):
    m = re.match(r'\s*([0-9.]+)%\s+(\d+)\s+(\S+)\s+(0x[0-9a-f]+)', l)
    if not m: continue
    pct, dso, a = float(m.group(1)), m.group(3), int(m.group(4), 16)
    name = '?'
    if 'libacrecomp' in dso:
        i = bisect.bisect_right(addrs, a) - 1
        name = names[i] if i >= 0 else '?'
    else: name = dso.rsplit('/', 1)[-1]
    fn[name] += pct; cat[category(dso, name)] += pct; total += pct
print(f"total {total:.1f} %")
for c, v in cat.most_common(): print(f"  {v:5.1f} %  {c}")
print("hottest functions:")
for n, v in fn.most_common(top): print(f"  {v:5.2f} %  {n[:90]}")
