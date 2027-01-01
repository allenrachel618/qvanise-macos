#!/usr/bin/env python3
"""Append a trustcache module (v2 hash entries) to an Apple trustcache container (module list format)."""
import struct, sys, os

def modules(d):
    cnt, hsz = struct.unpack_from('<2I', d, 0)
    offs = list(struct.unpack_from(f'<{cnt-1}I', d, 8)) if cnt > 1 else []
    starts = [hsz] + offs
    ends = offs + [len(d)]
    assert ends[-1] == len(d)
    return cnt, hsz, list(zip(starts, ends))

def build(mods):
    cnt = len(mods)
    hsz = 8 + 4 * (cnt - 1)
    out = bytearray(struct.pack('<2I', cnt, hsz))
    off = hsz
    offs = []
    for i, m in enumerate(mods):
        if i > 0:
            offs.append(off)
        off += len(m)
    if offs:
        out += struct.pack(f'<{len(offs)}I', *offs)
    for m in mods:
        out += m
    return bytes(out)

def main():
    src, dst = sys.argv[1], sys.argv[2]
    cdhashes = [bytes.fromhex(h) for h in sys.argv[3:]]
    for c in cdhashes:
        assert len(c) == 20, c.hex()
    d = open(src, 'rb').read()
    cnt, hsz, spans = modules(d)
    mods = [d[s:e] for s, e in spans]
    for m in mods:
        ver, uuid, n = struct.unpack_from('<I16sI', m, 0)
        assert ver == 2 and len(m) == 24 + 24 * n, (ver, len(m), n)
    uuid = b'\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0a\x0b\x0c\x0d\x0e\x0f\x10'
    body = struct.pack('<I', 2) + uuid + struct.pack('<I', len(cdhashes))
    for c in cdhashes:
        body += c + struct.pack('<I', 2)
    mods.append(body)
    out = build(mods)
    cnt2, hsz2, spans2 = modules(out)
    assert cnt2 == cnt + 1
    open(dst, 'wb').write(out)
    print('WROTE', dst, len(out), 'modules', cnt2, 'spans', [(hex(s), e - s) for s, e in spans2])

if __name__ == '__main__':
    main()
