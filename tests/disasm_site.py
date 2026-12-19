# disassemble the dump written by test_longstring.exe: the original site, the patched site and the cave
import struct, sys
import capstone
d = open(sys.argv[1], 'rb').read()
site, cave = struct.unpack_from('<QQ', d, 0)
n, = struct.unpack_from('<I', d, 16)
orig = d[20:20 + n]; patch = d[20 + n:20 + 2 * n]
m, = struct.unpack_from('<I', d, 20 + 2 * n)
code = d[24 + 2 * n:24 + 2 * n + m]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
def show(title, b, addr):
    print(title)
    for i in md.disasm(b, addr):
        print(f'  {i.address:x}: {i.bytes.hex(" "):<32} {i.mnemonic} {i.op_str}')
show(f'original site, 1.7.104 SkyrimSE.exe (ID 104661 +0x296), {n} bytes:', orig, site)
show('patched site:', patch, site)
show(f'cave at {cave:x} (test placement), {m} bytes:', code, cave)
first = next(md.disasm(patch, site))
print(f'site jmp target {int(first.op_str, 16):x} == cave {cave:x}: {int(first.op_str, 16) == cave}')
print(f'back (site + {n:#x}) = {site + n:x}')
