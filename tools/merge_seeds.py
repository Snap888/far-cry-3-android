#!/usr/bin/env python3
"""Merge seed lists (+ PE exports, TLS callbacks) into one sorted list.
usage: merge_seeds.py <exe> <out.json> <seeds.json>..."""
import json, sys, pefile
exe, out, srcs = sys.argv[1], sys.argv[2], sys.argv[3:]
pe = pefile.PE(exe)
base = pe.OPTIONAL_HEADER.ImageBase
text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
lo, hi = base + text.VirtualAddress, base + text.VirtualAddress + text.Misc_VirtualSize
seeds = set()
for p in srcs:
    for e in json.load(open(p)):
        a = e.get("address") if isinstance(e, dict) else e
        seeds.add(int(a, 0) if isinstance(a, str) else a)
n_exp = 0
if hasattr(pe, 'DIRECTORY_ENTRY_EXPORT'):
    for s in pe.DIRECTORY_ENTRY_EXPORT.symbols:
        va = base + s.address
        if lo <= va < hi: seeds.add(va); n_exp += 1
if hasattr(pe, 'DIRECTORY_ENTRY_TLS'):
    cb = pe.DIRECTORY_ENTRY_TLS.struct.AddressOfCallBacks
    img = pe.get_memory_mapped_image()
    while cb:
        v = int.from_bytes(img[cb - base:cb - base + 4], 'little')
        if not v: break
        seeds.add(v); cb += 4
seeds = sorted(a for a in seeds if lo <= a < hi)
json.dump([{"address": a} for a in seeds], open(out, "w"))
print(f"{len(seeds)} seeds ({n_exp} exports) -> {out}")
