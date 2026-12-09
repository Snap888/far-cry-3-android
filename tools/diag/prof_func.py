#!/usr/bin/env python3
"""cProfile disasm32.disassemble_function for one address. usage: prof_func.py <exe> <va>"""
import os, sys, cProfile, pstats
PC = os.environ["PCRECOMP"]
for sub in ("pe", "disasm"): sys.path.insert(0, os.path.join(PC, "tools", sub))
from pe_analyze import analyze_pe, build_iat_map
from disasm32 import Disassembler
exe, va = sys.argv[1], int(sys.argv[2], 0)
info = analyze_pe(exe); iat = build_iat_map(info)
dis = Disassembler(open(exe, "rb").read(), info.image_base, info.sections)
pr = cProfile.Profile(); pr.enable()
f = dis.disassemble_function(va, iat)
pr.disable()
print("blocks", len(f.blocks), "size", f.size)
pstats.Stats(pr).sort_stats("cumulative").print_stats(18)
