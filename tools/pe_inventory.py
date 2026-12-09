#!/usr/bin/env python3
"""PE inventory: header, sections (+entropy), imports per DLL, TLS, relocs, SafeSEH count.
usage: pe_inventory.py <exe> [--json out.json]"""
import sys, json, math, hashlib, collections
import pefile

def entropy(b):
    if not b: return 0.0
    c = collections.Counter(b); n = len(b)
    return -sum(v/n*math.log2(v/n) for v in c.values())

p = sys.argv[1]
data = open(p, 'rb').read()
pe = pefile.PE(data=data)
oh = pe.OPTIONAL_HEADER
out = {"file": p, "sha256": hashlib.sha256(data).hexdigest(), "size": len(data),
       "machine": hex(pe.FILE_HEADER.Machine), "image_base": hex(oh.ImageBase),
       "entry": hex(oh.ImageBase + oh.AddressOfEntryPoint), "size_of_image": hex(oh.SizeOfImage),
       "timestamp": pe.FILE_HEADER.TimeDateStamp, "linker": f"{oh.MajorLinkerVersion}.{oh.MinorLinkerVersion}",
       "subsystem": oh.Subsystem, "dll_chars": hex(oh.DllCharacteristics)}
out["sections"] = [{"name": s.Name.rstrip(b'\0').decode(errors='replace'), "va": hex(oh.ImageBase + s.VirtualAddress),
                    "vsize": hex(s.Misc_VirtualSize), "rsize": hex(s.SizeOfRawData), "chars": hex(s.Characteristics),
                    "entropy": round(entropy(s.get_data()), 2)} for s in pe.sections]
imps = {}
for e in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []):
    imps[e.dll.decode().lower()] = [(i.name.decode() if i.name else f"#{i.ordinal}") for i in e.imports]
out["imports"] = imps
out["import_count"] = sum(len(v) for v in imps.values())
out["delay_imports"] = {e.dll.decode().lower(): [(i.name.decode() if i.name else f"#{i.ordinal}") for i in e.imports]
                        for e in getattr(pe, 'DIRECTORY_ENTRY_DELAY_IMPORT', [])}
if hasattr(pe, 'DIRECTORY_ENTRY_TLS'):
    t = pe.DIRECTORY_ENTRY_TLS.struct
    out["tls"] = {"start": hex(t.StartAddressOfRawData), "end": hex(t.EndAddressOfRawData),
                  "index": hex(t.AddressOfIndex), "callbacks": hex(t.AddressOfCallBacks), "zero": t.SizeOfZeroFill}
out["relocs"] = sum(len(b.entries) for b in getattr(pe, 'DIRECTORY_ENTRY_BASERELOC', []))
lc = getattr(pe, 'DIRECTORY_ENTRY_LOAD_CONFIG', None)
if lc: out["safeseh_count"] = getattr(lc.struct, 'SEHandlerCount', None)
out["exports"] = len(pe.DIRECTORY_ENTRY_EXPORT.symbols) if hasattr(pe, 'DIRECTORY_ENTRY_EXPORT') else 0
if '--json' in sys.argv:
    json.dump(out, open(sys.argv[sys.argv.index('--json')+1], 'w'), indent=1)
imp = out.pop("imports")
print(json.dumps({k: v for k, v in out.items() if k != 'delay_imports'}, indent=1))
for d, names in imp.items():
    print(f"{d} ({len(names)}): {' '.join(names)}")
print("delay:", out["delay_imports"])
