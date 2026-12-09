#!/usr/bin/env python3
"""Time disasm32.disassemble_function over a slice of the sorted initial candidates.
usage: slow_funcs.py <exe> <seeds.json> <lo> <hi>"""
import json, os, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
PC = os.environ["PCRECOMP"]
for sub in ("pe", "disasm"): sys.path.insert(0, os.path.join(PC, "tools", sub))
from pe_analyze import analyze_pe, build_iat_map
from disasm32 import Disassembler, prologue_starts
exe, seeds_p, lo, hi = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
info = analyze_pe(exe); iat = build_iat_map(info); data = open(exe, "rb").read()
dis = Disassembler(data, info.image_base, info.sections)
seeds = {info.image_base + info.entry_point_rva} | {e["address"] for e in json.load(open(seeds_p))}
cs, ce = info.code_start, info.code_end
t = dis.find_branch_targets(cs, ce) | prologue_starts(dis.read_bytes(cs, ce - cs), cs) | seeds
cand = sorted(a for a in t if cs <= a < ce)
print(len(cand), "candidates; slice", hex(cand[lo]), hex(cand[min(hi, len(cand)-1)]), flush=True)
for i in range(lo, min(hi, len(cand))):
    a = cand[i]; t0 = time.time()
    f = dis.disassemble_function(a, iat)
    dt = time.time() - t0
    if dt > 0.5:
        print(f"{i} {a:#x} {dt:.1f}s blocks={len(f.blocks) if f else 0} size={f.size if f else 0}", flush=True)
print("done", flush=True)
