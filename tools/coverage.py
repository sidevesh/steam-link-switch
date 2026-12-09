#!/usr/bin/env python3
"""Shim coverage: which external symbols of the extracted Steam Link libs does the shim provide?

usage: coverage.py <external_syms.json> [lib-substring ...]
(external_syms.json is produced by tools/extract_syms.py from your own extracted libs)
"""
import json, re, sys, glob, collections
need = json.load(open(sys.argv[1]))
src = ''.join(open(f).read() for f in glob.glob('source/shim/*.c') + glob.glob('source/media/*_shim.c') + glob.glob('source/qt/qt_stubs.c'))
have = set(re.findall(r'SHIM_(?:AS|DATA)\("([^"]+)"', src)) | set(re.findall(r'\{ "(\w+)", \(void \*\)', src))
have |= set(re.findall(r'\bP\((\w+)\)', src)) | set(re.findall(r'SHIM_FN\((\w+)\)', src))
filt = sys.argv[2:]
groups = collections.OrderedDict([
    ('GL/EGL', r'^(gl[A-Z]|egl)'), ('NDK media/window/asset/sensor', r'^(AMedia|AMEDIA|ANativeWindow|AAsset|ALooper|ASensor|AndroidBitmap)'),
    ('OpenSL ES', r'^(sl|SL_)'), ('sockets/net', r'^(socket|connect|bind|send|recv|getaddr|freeaddr|getsock|setsock|poll|ppoll|select|if_|inet_|accept|listen|gai_|gethostby|getnameinfo|getpeername|__FD|__cmsg)'),
])
by_lib = collections.defaultdict(list)
for s, libs in need.items():
    if filt and not any(any(f in l for f in filt) for l in libs): continue
    by_lib['have' if s in have else 'missing'].append(s)
print(f"external symbols considered: {len(by_lib['have'])+len(by_lib['missing'])}; provided: {len(by_lib['have'])}; missing: {len(by_lib['missing'])}")
rest = list(by_lib['missing'])
for g, rx in groups.items():
    m = [s for s in rest if re.match(rx, s)]
    rest = [s for s in rest if s not in m]
    print(f"  missing [{g}]: {len(m)}")
print(f"  missing [other]: {len(rest)}")
print('   ', ' '.join(sorted(rest)))
