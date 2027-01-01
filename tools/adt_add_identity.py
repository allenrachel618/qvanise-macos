#!/usr/bin/env python3
"""Insert serial-number / mlb-serial-number properties into an NT01 payload ADT (flat ADT format)."""
import struct, sys

def parse_adt(data):
    """Return dict path->node info. path is tuple of node names below root (root = ())."""
    nodes = {}
    end = [None]
    def walk(off, path):
        nprops, nchild = struct.unpack_from('<II', data, off)
        pos = off + 8
        name = None
        props = {}
        for _ in range(nprops):
            key = data[pos:pos + 32].split(b'\0', 1)[0].decode('latin1')
            ln = struct.unpack_from('<I', data, pos + 32)[0]
            val = data[pos + 36:pos + 36 + ln]
            props[key] = val
            if key == 'name':
                name = val.rstrip(b'\0').decode('latin1')
            pos += 36 + ((ln + 3) & ~3)
        mypath = path
        if name is not None:
            mypath = path + (name,)
        nodes[mypath] = {'start': off, 'nprops': nprops, 'nchild': nchild,
                         'props_end': pos, 'props': props}
        for _ in range(nchild):
            pos = walk(pos, mypath)
        return pos
    walk(0, ())
    return nodes

def enc_prop(key, value):
    kb = key.encode('ascii')
    assert len(kb) < 32
    raw = struct.pack('<32sI', kb, len(value)) + value
    raw += b'\0' * ((-len(value)) % 4)
    return raw

def add_identity(adt: bytearray, serial: str, mlb: str):
    nodes = parse_adt(bytes(adt))
    # per-node: (node_start, props_end, [raw props])
    plan = []
    root = nodes[('device-tree',)]
    plan.append((root['start'], root['props_end'], [
        enc_prop('serial-number', serial.encode('ascii') + b'\0'),
        enc_prop('mlb-serial-number', mlb.encode('ascii') + b'\0'),
    ]))
    ch = nodes.get(('device-tree', 'chosen'))
    if ch is not None:
        plan.append((ch['start'], ch['props_end'], [
            enc_prop('mlb-serial-number', mlb.encode('ascii') + b'\0'),
        ]))
    # insert later offsets first so earlier offsets stay valid
    for _start, off, raws in sorted(plan, key=lambda e: -e[1]):
        adt[off:off] = b''.join(raws)
    # bump nprops at node starts; account for insertions that landed before each node start
    for start, _off, raws in sorted(plan, key=lambda e: e[0]):
        shift = sum(len(r) for (_s, o, rlist) in plan if o <= start for r in rlist)
        real = start + shift
        v = struct.unpack_from('<I', adt, real)[0]
        struct.pack_into('<I', adt, real, v + len(raws))
    return nodes

if __name__ == '__main__':
    src, dst, serial, mlb = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
    data = bytearray(open(src, 'rb').read())
    nodes = parse_adt(bytes(data))
    print('nodes', ['.'.join(p) if p else '<root>' for p in nodes])
    print('root nprops', nodes[('device-tree',)]['nprops'], 'nchild', nodes[('device-tree',)]['nchild'], 'len', len(data))
    add_identity(data, serial, mlb)
    chk = parse_adt(bytes(data))
    # validation: full parse must consume entire buffer
    def total_len(data):
        pos = [0]
        def walk(off):
            nprops, nchild = struct.unpack_from('<II', data, off)
            p = off + 8
            for _ in range(nprops):
                ln = struct.unpack_from('<I', data, p + 32)[0]
                p += 36 + ((ln + 3) & ~3)
            for _ in range(nchild):
                p = walk(p)
            return p
        return walk(0)
    assert total_len(bytes(data)) == len(data), (total_len(bytes(data)), len(data))
    assert chk[('device-tree',)]['props'].get('serial-number') == serial.encode() + b'\0'
    assert chk[('device-tree',)]['props'].get('mlb-serial-number') == mlb.encode() + b'\0'
    assert chk[('device-tree', 'chosen')]['props'].get('mlb-serial-number') == mlb.encode() + b'\0'
    open(dst, 'wb').write(data)
    print('WROTE', dst, len(data))
