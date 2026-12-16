#!/usr/bin/env python3
# traduz_constantes.py <tradutor antigo> <tradutor novo> <shader.ll>...: traduz o mesmo shader com varios conjuntos de
# function constants (tudo zero, e sorteios fixos) e compara tempo de CPU e tamanho do SPIR-V.
import ctypes as C, random, re, sys, time
def abre(p):
    h = C.CDLL(p); getattr(h, 'nvmtl_translate_set_caps', lambda x: 0)(3); f = h.nvmtl_translate_fc; f.restype = C.c_int; return h, f
def traduz(hf, ll, est, cs):
    h, f = hf; n = len(cs); I = (C.c_uint32 * n)(*[c[0] for c in cs]); Z = (C.c_uint32 * n)(*[len(c[1]) for c in cs])
    b = [C.create_string_buffer(c[1], len(c[1])) for c in cs]; P = (C.c_void_p * n)(*[C.addressof(x) for x in b]); o = C.c_void_p(); l = C.c_size_t(); e = C.create_string_buffer(400)
    t = time.thread_time(); r = f(ll, est, I, Z, P, C.c_size_t(n), C.byref(o), C.byref(l), e, C.c_size_t(400)); t = (time.thread_time() - t) * 1e3
    if r: return t, None, e.value.decode(errors='replace')[:150]
    d = C.string_at(o, l.value); h.nvmtl_translate_free(o, l); return t, d, ''
TAM = {'bool': 1, 'char': 1, 'uchar': 1, 'short': 2, 'ushort': 2, 'half': 2, 'int': 4, 'uint': 4, 'float': 4}
V, N = abre(sys.argv[1]), abre(sys.argv[2]); sv = sn = 0
for p in sys.argv[3:]:
    ll = open(p, 'rb').read(); tx = ll.decode(errors='replace'); md = dict(re.findall(r'^!(\d+) = (.*)$', tx, re.M)); cs = []
    for k in re.findall(r'!(\d+)', re.search(r'^!air\.function_constants = !\{(.*)\}', tx, re.M)[1]):
        m = re.search(r'!"(\w+)", !"([^"]+)", i32 (\d+), i1', md[k])
        if m: cs.append((int(m[3]), m[1], m[2]))
    est = b'fragment' if '!air.fragment =' in tx else b'vertex'; random.seed(7); print(p[-20:], est.decode(), len(cs), 'constantes', [c[2] for c in cs[:4]])
    for v in range(6):
        val = []
        for i, t, nome in cs:
            b = re.fullmatch(r'([a-z]+?)([234]?)', t); n = int(b[2] or 1); tam = TAM[b[1]] * (4 if n == 3 else n); x = 0 if v == 0 or random.random() < .7 else random.randrange(2 if t == 'bool' else 4)
            if nome == 'fc_generic': x = int(v == 1)
            val.append((i, x.to_bytes(tam, 'little')))
        a, b = traduz(V, ll, est, val), traduz(N, ll, est, val); sv += a[0]; sn += b[0]
        print(f"  conjunto {v}: antes {a[0]:7.0f} ms {len(a[1] or b''):7d} B | agora {b[0]:7.0f} ms {len(b[1] or b''):7d} B {'iguais' if a[1]==b[1] else ''} {a[2] or b[2]}")
print(f'total: {sv:.0f} ms -> {sn:.0f} ms')
