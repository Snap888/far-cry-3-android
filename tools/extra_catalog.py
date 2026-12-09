#!/usr/bin/env python3
"""Catalog functions the static discovery missed (indirect-only targets seen at run time).

  extra_catalog.py <exe> <main_catalog.json> <extra_funcs.txt> <out_catalog_extra.json>

extra_funcs.txt: one hex VA per line (# comments; TM_ICALL_COLLECT output "VA FROM KIND"
works too). Each VA is disassembled with pcrecomp disasm32 (same as the main catalog), and
direct call targets that neither catalog has are added as well, to a fixpoint. The result is
lifted into gen/extra with --prefix extra_ (runtime/src/core.c looks it up after the main
dispatch table)."""
import json, os, sys
PC = os.environ.get("PCRECOMP", os.path.join(os.path.dirname(__file__), "..", "third_party", "pcrecomp"))
for sub in ("pe", "disasm"): sys.path.insert(0, os.path.join(PC, "tools", sub))
from pe_analyze import analyze_pe, build_iat_map
from disasm32 import Disassembler
exe, main_p, list_p, out_p = sys.argv[1:5]
info = analyze_pe(exe); iat = build_iat_map(info)
dis = Disassembler(open(exe, "rb").read(), info.image_base, info.sections)
have = {f["address"] for f in json.load(open(main_p))["functions"]}
want = []
for line in open(list_p):
    line = line.split("#", 1)[0].strip()
    if line: want.append(int(line.split()[0], 16))
funcs, queue = {}, [v for v in dict.fromkeys(want) if v not in have]
while queue:
    va = queue.pop()
    if va in funcs or va in have or not (info.code_start <= va < info.code_end): continue
    f = dis.disassemble_function(va, iat)
    if not (f and f.blocks): print(f"  {va:08X}: no code"); continue
    funcs[va] = f
    queue += [t for t in f.calls_to if t not in have and t not in funcs]
doc = {"exe": os.path.basename(exe), "image_base": info.image_base, "code_start": info.code_start,
       "code_end": info.code_end, "functions": []}
for f in sorted(funcs.values(), key=lambda f: f.address):
    doc["functions"].append({"address": f.address, "end": f.end, "size": f.size, "entry_kind": "extra",
        "is_thunk": f.is_thunk, "jump_targets": sorted(f.jump_targets), "calls_to": sorted(f.calls_to),
        "blocks": [[b.start, b.end, sorted(set(b.successors)), int(b.is_exit)]
                   for b in sorted(f.blocks.values(), key=lambda b: b.start)]})
json.dump(doc, open(out_p, "w"))
print(f"{len(doc['functions'])} extra functions ({len(want)} requested) -> {out_p}")
