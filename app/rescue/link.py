"""Links one COFF object into an EFI application, since the Command Line Tools have no PE linker: link.py in.obj out.efi"""
import struct, sys
d = open(sys.argv[1], 'rb').read(); mach, ns, _, symp, nsym, opt, _ = struct.unpack_from('<HHIIIHH', d); assert mach == 0x8664
A = 0x1000; up = lambda n, a=A: (n + a - 1) // a * a
secs = []
for i in range(ns):
    n, _, _, size, raw, rel, _, nrel, _, ch = struct.unpack_from('<8sIIIIIIHHI', d, 20 + opt + 40 * i); n = n.rstrip(b'\0').decode()
    secs.append(dict(n=n, data=bytearray(d[raw:raw + size]), rel=rel, nrel=nrel, keep=n.split('$')[0] in ('.text', '.rdata') and size > 0))
    assert not (n.split('$')[0] in ('.data', '.bss') and size), 'writable data is not supported'
body = {'.text': bytearray(), '.rdata': bytearray()}
for s in secs:
    if s['keep']: b = body[s['n'].split('$')[0]]; b += b'\0' * (-len(b) % 16); s['off'] = len(b); b += s['data']
rva = {'.text': A, '.rdata': A + up(len(body['.text']))}; reloc = rva['.rdata'] + up(len(body['.rdata']))
syms = []; i = 0
while i < nsym:
    raw, val, sec, _, _, aux = struct.unpack_from('<8sIhHBB', d, symp + 18 * i)
    name = raw.rstrip(b'\0') if raw[:4] != b'\0\0\0\0' else d[symp + 18 * nsym + struct.unpack('<I', raw[4:])[0]:].split(b'\0')[0]
    syms += [(name.decode(), val, sec)] + [None] * aux; i += 1 + aux
def addr(k):
    n, v, s = syms[k]; assert s > 0, 'undefined: ' + n
    t = secs[s - 1]; assert t['keep'], n; return rva[t['n'].split('$')[0]] + t['off'] + v
for s in secs:
    if not s['keep']: continue
    k = s['n'].split('$')[0]
    for r in range(s['nrel']):
        at, sym, ty = struct.unpack_from('<IIH', d, s['rel'] + 10 * r); assert 4 <= ty <= 9, 'relocation %d' % ty      # REL32 to REL32_5 only: nothing to fix at load
        o = s['off'] + at; add = struct.unpack_from('<i', body[k], o)[0]
        struct.pack_into('<i', body[k], o, addr(sym) + add - (rva[k] + o + 4 + ty - 4))
entry = next(addr(i) for i, s in enumerate(syms) if s and s[0] == 'efi_main')
parts = [(b'.text', rva['.text'], bytes(body['.text']), 0x60000020), (b'.rdata', rva['.rdata'], bytes(body['.rdata']), 0x40000040), (b'.reloc', reloc, struct.pack('<IIHH', A, 12, 0, 0), 0x42000040)]
h = bytearray(A); h[0:2] = b'MZ'; struct.pack_into('<I', h, 60, 64)
struct.pack_into('<4sHHIIIHH', h, 64, b'PE\0\0', 0x8664, 3, 0, 0, 0, 240, 0x22e)
struct.pack_into('<HBBIIIII', h, 88, 0x20b, 0, 0, up(len(parts[0][2])), up(len(parts[1][2])) + A, 0, entry, A)
struct.pack_into('<QIIHHHHHHIIIIHHQQQQII', h, 112, 0, A, A, 0, 0, 0, 0, 0, 0, 0, reloc + A, A, 0, 10, 0, 0, 0, 0, 0, 0, 16)
struct.pack_into('<II', h, 88 + 112 + 40, reloc, 12)
for i, (n, va, b, ch) in enumerate(parts): struct.pack_into('<8sIIIIIIHHI', h, 328 + 40 * i, n, up(len(b)), va, up(len(b)), va, 0, 0, 0, 0, ch)
out = bytes(h) + b''.join(b + b'\0' * (up(len(b)) - len(b)) for _, _, b, _ in parts); open(sys.argv[2], 'wb').write(out)
