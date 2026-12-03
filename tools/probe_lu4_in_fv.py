#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Scratch probe: does a given FV contain the LU4 GUID constant / HideUfsLun4 strings,
and which FFS module encloses each hit. Read-only."""
import struct, sys, os
sys.stdout.reconfigure(encoding='utf-8', errors='replace')

LU4 = bytes.fromhex('85193fd307f1854abe3868dc7ad32cea')   # D33F1985-F107-4A85-BE38-68DC7AD32CEA (LE)
RAMMAN = bytes.fromhex('c010c0f4f196494bbfdae982b807f44e')  # f4c010c0-96f1-4b49-bfda-e982b807f44e (LE)
FFS_TYPE = {0x07: 'DRIVER', 0x09: 'APPLICATION', 0x0B: 'FV_IMAGE', 0x02: 'FREEFORM'}

def align(n, a=8):
    return (n + a - 1) // a * a

def guid_str(g):
    d1, d2, d3 = struct.unpack_from('<IHH', g, 0)
    return '%08x-%04x-%04x-%s-%s' % (d1, d2, d3, g[8:10].hex(), g[10:16].hex())

def walk(buf, start, end):
    out, pos = [], start
    while pos + 24 <= end:
        g = buf[pos:pos+16]
        if g == b'\x00' * 16:
            break
        t = buf[pos+0x12]
        size = buf[pos+0x14] | (buf[pos+0x15] << 8) | (buf[pos+0x16] << 16)
        if size < 24 or pos + size > end:
            break
        out.append((pos, g, t, size))
        pos = align(pos + size, 8)
    return out

def ui_of(buf, pos, size):
    p, end = pos + 24, pos + size
    while p + 4 <= end:
        ssz = buf[p] | (buf[p+1] << 8) | (buf[p+2] << 16)
        st = buf[p+3]
        if st == 0x15 and ssz >= 4:  # UI section: 1 byte len + UTF-16
            ln = buf[p+4]
            try:
                return ''.join(c if 32 <= ord(c) < 127 else '.' for c in buf[p+5:p+5+ln*2].decode('utf-16-le', 'ignore'))
            except Exception:
                return ''
        if ssz < 4:
            break
        p = align(p + ssz, 4)
    return ''

def report(path, label):
    print('=' * 70)
    print(label, os.path.basename(path), os.path.getsize(path), 'B')
    buf = open(path, 'rb').read()
    fvh = buf.find(b'_FVH')
    if fvh < 0:
        print('  no FV header'); return
    off = fvh - 0x28
    fvlen = struct.unpack_from('<Q', buf, off + 0x20)[0]
    ent = walk(buf, off + struct.unpack_from('<H', buf, off + 0x30)[0], min(off + fvlen, len(buf)))
    print('  FFS entries:', len(ent))
    for pat, name in ((LU4, 'LU4 GUID'), (RAMMAN, 'RamManager GUID')):
        hits = [i for i in range(len(buf)) if buf.startswith(pat, i)]
        print('  %-16s hits=%d' % (name, len(hits)))
        for h in hits[:8]:
            owner = '?'
            for (p, g, t, s) in ent:
                if p <= h < p + s:
                    owner = '%s(%s)' % (guid_str(g), ui_of(buf, p, s))
            print('     @0x%X  owner=%s' % (h, owner))
    for s in (b'HideUfsLun4', b'Hidden firmware-only'):
        a = buf.count(s)
        u = buf.count(s.decode().encode('utf-16-le'))
        print('  %-22s ascii=%d utf16=%d' % (s.decode(), a, u))

for arg in sys.argv[1:]:
    label = '>>>'
    report(arg, label)

