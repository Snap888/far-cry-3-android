#!/usr/bin/env python3
"""Replay ORIGINAL x86 code from a guest snapshot in Unicorn (the oracle for lifting bugs).

  replay.py <memdump.idx> <regs.txt> <start_va> [--stop VA ...] [--watch VA ...]
            [--log run.log] [--imports gen/recomp_imports.c] [--max-insns N] [--trace-calls]

The snapshot comes from the runtime (tm_memdump_sync + a regs file, see runtime/src/ac_game.c):
every committed non-zero guest page plus eax..edi and the thread's TEB (fs base). Pages the dump
does not hold read as zero (they were committed zero pages or are touched first here); the null
page stays unmapped. Imports are the runtime's synthetic shim addresses: the IAT in the dump and
the GetProcAddress lines of the run log name them, and a few are emulated here (critical
sections, TLS, interlocked, heap/virtual memory as bump allocators). Anything else stops the
replay with its name.

--watch VA prints eax (and a counter) each time execution reaches VA; --stop VA ends the replay.
"""
import argparse, re, struct, sys
from unicorn import Uc, UcError, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UC_PROT_ALL
from unicorn.x86_const import *

ap = argparse.ArgumentParser()
ap.add_argument("idx"); ap.add_argument("regs"); ap.add_argument("start")
ap.add_argument("--stop", action="append", default=[])
ap.add_argument("--watch", action="append", default=[])
ap.add_argument("--log"); ap.add_argument("--imports", default="gen/recomp_imports.c")
ap.add_argument("--max-insns", type=int, default=2_000_000_000)
ap.add_argument("--trace-calls", action="store_true")
ap.add_argument("--watch-all", action="store_true", help="print every watch hit")
ap.add_argument("--stop-hit", help="VA:N  stop when VA is reached for the Nth time")
ap.add_argument("--compare", help="memdump .idx of the lifted run at the stop point: print differing bytes")
ap.add_argument("--wwatch", help="LO:HI  report every write into [LO, HI) with eip and the current --watch hit count")
a = ap.parse_args()

uc = Uc(UC_ARCH_X86, UC_MODE_32)
PAGE = 0x1000
mapped = set()
def map_page(va):
    p = va & ~(PAGE - 1)
    if p in mapped: return
    uc.mem_map(p, PAGE, UC_PROT_ALL); mapped.add(p)

binp = a.idx[:-4] + ".bin"
blob = open(binp, "rb").read()
for line in open(a.idx):
    va, ln, off = (int(x, 16) for x in line.split())
    for k in range(0, ln, PAGE): map_page(va + k)
    uc.mem_write(va, blob[off:off + ln])
print(f"[replay] {len(mapped)} pages from {binp}")

regs = {}
for line in open(a.regs):
    k, v = line.split(); regs[k] = int(v, 16)

# shim VA -> import name
SHIM_LO, SHIM_HI = 0xFFE00000, 0xFFF10000
names = {}
for m in re.finditer(r'\{ 0x([0-9A-F]{8})u, "([^"]+)" \}', open(a.imports).read()):
    slot = int(m.group(1), 16)
    try: names[struct.unpack("<I", uc.mem_read(slot, 4))[0]] = m.group(2)
    except UcError: pass
if a.log:
    for m in re.finditer(r'GetProcAddress\(([^,]+), ([^)]+)\) -> ([0-9A-F]{8})', open(a.log, errors="replace").read()):
        names[int(m.group(3), 16)] = f"{m.group(1).lower()}!{m.group(2)}"
for p in range(SHIM_LO, SHIM_HI, PAGE):
    if p not in mapped: uc.mem_map(p, PAGE, UC_PROT_ALL); mapped.add(p)
uc.mem_write(SHIM_LO, b"\xC3" * (SHIM_HI - SHIM_LO))

# fs: a GDT with one data descriptor based at the TEB
GDT = 0xFEF00000
uc.mem_map(GDT, PAGE, UC_PROT_ALL); mapped.add(GDT)
def desc(base, limit, access, flags):
    return struct.pack("<HHBBBB", limit & 0xFFFF, base & 0xFFFF, (base >> 16) & 0xFF, access,
                       ((limit >> 16) & 0xF) | (flags << 4), (base >> 24) & 0xFF)
uc.mem_write(GDT + 8 * 2, desc(0, 0xFFFFF, 0x92, 0xC))            # flat data: present, ring 0, RW; 4K gran, 32-bit
uc.mem_write(GDT + 8 * 3, desc(regs["fs"], 0xFFFFF, 0x92, 0xC))   # fs: the TEB
uc.reg_write(UC_X86_REG_GDTR, (0, GDT, 8 * 16 - 1, 0))
for seg in (UC_X86_REG_SS, UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_GS): uc.reg_write(seg, 2 << 3)
uc.reg_write(UC_X86_REG_FS, 3 << 3)

for r, k in ((UC_X86_REG_EAX, "eax"), (UC_X86_REG_ECX, "ecx"), (UC_X86_REG_EDX, "edx"), (UC_X86_REG_EBX, "ebx"),
             (UC_X86_REG_ESP, "esp"), (UC_X86_REG_EBP, "ebp"), (UC_X86_REG_ESI, "esi"), (UC_X86_REG_EDI, "edi")):
    uc.reg_write(r, regs[k])

def u32(va): return struct.unpack("<I", uc.mem_read(va, 4))[0]
def w32(va, v): uc.mem_write(va, struct.pack("<I", v & 0xFFFFFFFF))

# bump allocator for HeapAlloc / VirtualAlloc during the replay
bump = [0xA0000000]
def alloc(n, align=16):
    p = (bump[0] + align - 1) & ~(align - 1)
    bump[0] = p + n
    for k in range(p & ~(PAGE - 1), p + n, PAGE): map_page(k)
    return p
teb = regs["fs"]
last_error = [0]
def imp(name, args):
    n = name.split("!")[-1]
    if n in ("EnterCriticalSection", "LeaveCriticalSection", "DeleteCriticalSection", "InitializeCriticalSection"): return 0, 1
    if n == "TryEnterCriticalSection": return 1, 1
    if n == "InitializeCriticalSectionAndSpinCount": return 1, 2
    if n == "TlsGetValue": return u32(teb + 0xE10 + 4 * args[0]), 1
    if n == "TlsSetValue": w32(teb + 0xE10 + 4 * args[0], args[1]); return 1, 2
    if n == "GetLastError": return last_error[0], 0
    if n == "SetLastError": last_error[0] = args[0]; return 0, 1
    if n == "GetCurrentThreadId": return u32(teb + 0x24), 0
    if n in ("InterlockedIncrement", "InterlockedDecrement"):
        v = (u32(args[0]) + (1 if n == "InterlockedIncrement" else -1)) & 0xFFFFFFFF; w32(args[0], v); return v, 1
    if n == "InterlockedExchange": o = u32(args[0]); w32(args[0], args[1]); return o, 2
    if n == "InterlockedExchangeAdd": o = u32(args[0]); w32(args[0], o + args[1]); return o, 2
    if n == "InterlockedCompareExchange":
        o = u32(args[0])
        if o == args[2]: w32(args[0], args[1])
        return o, 3
    if n in ("EncodePointer", "DecodePointer"): return args[0], 1
    if n in ("Sleep",): return 0, 1
    if n == "SwitchToThread": return 1, 0
    if n == "HeapAlloc": return alloc(args[2]), 3
    if n == "HeapFree": return 1, 3
    if n == "VirtualAlloc":
        if args[0]: return args[0], 4
        return alloc(args[1], 0x10000), 4
    if n == "VirtualFree": return 1, 3
    return None, None

stops = {int(x, 0) for x in a.stop}
stop_hit = None
if a.stop_hit:
    va_, n_ = a.stop_hit.split(":"); stop_hit = [int(va_, 0), int(n_), 0]
watch = {int(x, 0): 0 for x in a.watch}
count = [0]
state = {"why": None}
def on_code(uc_, addr, size, _):
    count[0] += 1
    if count[0] > a.max_insns: state["why"] = "instruction budget"; uc.emu_stop(); return
    if SHIM_LO <= addr < SHIM_HI:
        name = names.get(addr, f"shim@{addr:08X}")
        esp = uc.reg_read(UC_X86_REG_ESP)
        ret = u32(esp); args = [u32(esp + 4 + 4 * i) for i in range(6)]
        v, n = imp(name, args)
        if v is None:
            state["why"] = f"unemulated import {name} from {ret:08X}"; uc.emu_stop(); return
        if a.trace_calls: print(f"  {name}({', '.join('%X' % x for x in args[:n])}) -> {v:08X}")
        uc.reg_write(UC_X86_REG_EAX, v)
        uc.reg_write(UC_X86_REG_ESP, esp + 4 + 4 * n)
        uc.reg_write(UC_X86_REG_EIP, ret)
        return
    if addr in watch:
        watch[addr] += 1
        eax = uc.reg_read(UC_X86_REG_EAX)
        if a.watch_all or watch[addr] <= 3 or eax == 0xFFFFFFFF or watch[addr] % 200 == 0:
            print(f"[replay] {addr:08X} #{watch[addr]} eax={eax:08X}")
        if eax == 0xFFFFFFFF:
            state["why"] = f"eax=-1 at watch {addr:08X} #{watch[addr]}"; uc.emu_stop(); return
    if stop_hit and addr == stop_hit[0]:
        stop_hit[2] += 1
        if stop_hit[2] == stop_hit[1]: state["why"] = f"hit {stop_hit[2]} of {addr:08X}"; uc.emu_stop(); return
    if addr in stops:
        state["why"] = f"stop at {addr:08X}"; uc.emu_stop()

def on_unmapped(uc_, access, addr, size, value, _):
    if addr < 0x10000:
        state["why"] = f"null-page access {addr:08X} at eip {uc.reg_read(UC_X86_REG_EIP):08X}"; return False
    map_page(addr)
    if (addr + size - 1) & ~(PAGE - 1) != addr & ~(PAGE - 1): map_page(addr + size - 1)
    return True

uc.hook_add(UC_HOOK_CODE, on_code)
uc.hook_add(UC_HOOK_MEM_UNMAPPED, on_unmapped)
if a.wwatch:
    from unicorn import UC_HOOK_MEM_WRITE
    wlo, whi = (int(x, 0) for x in a.wwatch.split(":"))
    wseen = {}
    def on_write(uc_, access, addr, size, value, _):
        eip = uc.reg_read(UC_X86_REG_EIP)
        k = (eip, size)
        wseen[k] = wseen.get(k, 0) + 1
        if wseen[k] <= 3:
            hits = ",".join(str(n) for n in watch.values())
            print(f"[wwatch] {addr:08X} <- {value & ((1 << (8 * size)) - 1):0{2 * size}X} ({size}) at eip {eip:08X} (watch hits {hits})")
    uc.hook_add(UC_HOOK_MEM_WRITE, on_write, begin=wlo, end=whi - 1)
start = int(a.start, 0)
try:
    uc.emu_start(start, 0xFFFFFFFF)
except UcError as e:
    state["why"] = state["why"] or f"fault {e} at eip {uc.reg_read(UC_X86_REG_EIP):08X}"
print(f"[replay] ended: {state['why']} after {count[0]} instructions; eax={uc.reg_read(UC_X86_REG_EAX):08X}")
for va, n in watch.items(): print(f"[replay] watch {va:08X}: {n} hits")

if a.compare:
    other = {}
    ob = open(a.compare[:-4] + ".bin", "rb").read()
    for line in open(a.compare):
        va, ln, off = (int(x, 16) for x in line.split())
        for k in range(0, ln, PAGE): other[va + k] = ob[off + k:off + k + PAGE]
    zero = bytes(PAGE)
    esp = uc.reg_read(UC_X86_REG_ESP)
    diffs = []
    for p in sorted(set(mapped) | set(other)):
        if SHIM_LO <= p < SHIM_HI or p == GDT or p >= 0xA0000000 and p < 0xB0000000: continue
        mine = bytes(uc.mem_read(p, PAGE)) if p in mapped else zero
        theirs = other.get(p, zero)
        if mine == theirs: continue
        i = 0
        while i < PAGE:
            if mine[i] != theirs[i]:
                j = i
                while j < PAGE and mine[j] != theirs[j]: j += 1
                diffs.append((p + i, mine[i:j], theirs[i:j])); i = j
            else: i += 1
    print(f"[compare] {len(diffs)} differing ranges (esp {esp:08X}, TEB {teb:08X})")
    for va, m, o in diffs[:int(__import__("os").environ.get("CMP_MAX", "60"))]:
        print(f"  {va:08X} len {len(m):3}  oracle {m[:16].hex()}  lifted {o[:16].hex()}")
