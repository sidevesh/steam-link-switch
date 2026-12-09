#!/usr/bin/env python3
"""Minimal read-only DEX parser: list methods of selected classes (name, signature, flags).
usage: python3 -I tools/dexinfo.py classes.dex [class-substring ...]"""
import struct, sys

def uleb(d, p):
    r = s = 0
    while True:
        b = d[p]; p += 1; r |= (b & 0x7f) << s; s += 7
        if not b & 0x80: return r, p

def main():
    d = open(sys.argv[1], 'rb').read(); want = sys.argv[2:]
    u32 = lambda o: struct.unpack_from('<I', d, o)[0]
    n_str, o_str = u32(0x38), u32(0x3c); n_type, o_type = u32(0x40), u32(0x44)
    n_proto, o_proto = u32(0x48), u32(0x4c); n_meth, o_meth = u32(0x58), u32(0x5c); n_cls, o_cls = u32(0x60), u32(0x64)
    def string(i):
        p = u32(o_str + 4 * i); _, p = uleb(d, p); e = d.index(b'\0', p); return d[p:e].decode('utf8', 'replace')
    types = [string(u32(o_type + 4 * i)) for i in range(n_type)]
    def proto(i):
        _, ret, params = struct.unpack_from('<III', d, o_proto + 12 * i)
        ps = []
        if params:
            n = u32(params); ps = [types[struct.unpack_from('<H', d, params + 4 + 2 * k)[0]] for k in range(n)]
        return '(' + ''.join(ps) + ')' + types[ret]
    meths = []
    for i in range(n_meth):
        c, p, n = struct.unpack_from('<HHI', d, o_meth + 8 * i); meths.append((types[c], string(n), proto(p)))
    FL = [(1, 'public'), (2, 'private'), (4, 'protected'), (8, 'static'), (0x100, 'native'), (0x400, 'abstract')]
    for i in range(n_cls):
        ci, acc, sup, ifs, src, ann, cdata, sv = struct.unpack_from('<8I', d, o_cls + 32 * i)
        cname = types[ci]
        if want and not any(w in cname for w in want): continue
        print(f"class {cname}  extends {types[sup] if sup != 0xffffffff else '-'}")
        if not cdata: continue
        p = cdata; sf, inf, dm, vm = [], 0, 0, 0
        ns, ni, nd, nv = [], 0, 0, 0
        ns, p = uleb(d, p); ni, p = uleb(d, p); nd, p = uleb(d, p); nv, p = uleb(d, p)
        for _ in range(ns + ni): _, p = uleb(d, p); _, p = uleb(d, p)
        for grp, n in (('direct', nd), ('virtual', nv)):
            idx = 0
            for _ in range(n):
                diff, p = uleb(d, p); fl, p = uleb(d, p); code, p = uleb(d, p); idx += diff
                c, name, sig = meths[idx]
                print(f"  {' '.join(t for b, t in FL if fl & b):28s} {name}{sig}")
main()
