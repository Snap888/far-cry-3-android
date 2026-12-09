import struct, sys
data = open('ref/AssassinsCreed_Dx9.exe', 'rb').read()
pe = struct.unpack_from('<I', data, 0x3C)[0]
nsec = struct.unpack_from('<H', data, pe + 6)[0]; optsz = struct.unpack_from('<H', data, pe + 20)[0]
base = struct.unpack_from('<I', data, pe + 24 + 28)[0]
secs = []
for i in range(nsec):
    o = pe + 24 + optsz + 40 * i
    name = data[o:o+8].rstrip(b'\0'); vsz, vaddr, rsz, raw = struct.unpack_from('<IIII', data, o + 8)
    secs.append((name, vaddr, vsz, raw, rsz))
def va(off):
    for n, v, vs, r, rs in secs:
        if r <= off < r + rs: return base + v + off - r
def off(va_):
    for n, v, vs, r, rs in secs:
        if base + v <= va_ < base + v + rs: return va_ - base - v + r
if __name__ == '__main__':
    for s in sys.argv[1:]:
        b = b'\0' + s.encode() + b'\0'
        i = data.find(b)
        print(s, hex(va(i + 1)) if i >= 0 else None)
