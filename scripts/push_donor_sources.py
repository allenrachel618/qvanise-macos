#!/usr/bin/env python3
"""Push the minimal private donor headers/scripts into the private UniXNU mirror
via api.github.com (under donor/UniXNU-qvanise/...). Never prints GH_TOKEN.
"""
import base64
import json
import os
import subprocess
from pathlib import Path

OWNER = 'allenrachel618'
REPO = 'UniXNU'
API = f'repos/{OWNER}/{REPO}'
DONOR = Path('/home/rog/projects/UniXNU-qvanise/kernel')
FILES = {
    'donor/UniXNU-qvanise/package/QcomRpmh.c': DONOR / 'package/QcomRpmh.c',
    'donor/UniXNU-qvanise/package/QcomRpmh.h': DONOR / 'package/QcomRpmh.h',
    'donor/UniXNU-qvanise/package/GpuPowerBoard.h': DONOR / 'package/GpuPowerBoard.h',
    'donor/UniXNU-qvanise/scripts/build-gop-legacy-display-27.py':
        DONOR / 'scripts/build-gop-legacy-display-27.py',
    'donor/UniXNU-qvanise/drivers/QcomDwc3/QcomDwc3.cpp':
        DONOR / 'drivers/QcomDwc3/QcomDwc3.cpp',
    'donor/UniXNU-qvanise/drivers/QcomDwc3/QcomEusb2Phy.h':
        DONOR / 'drivers/QcomDwc3/QcomEusb2Phy.h',
    'donor/UniXNU-qvanise/drivers/QcomDwc3/QcomQmpUsb3.h':
        DONOR / 'drivers/QcomDwc3/QcomQmpUsb3.h',
    'donor/UniXNU-qvanise/drivers/QcomDwc3/QcomUcsi.h':
        DONOR / 'drivers/QcomDwc3/QcomUcsi.h',
    'donor/UniXNU-qvanise/drivers/QvaniseHidInput/NativeHidInput.cpp':
        DONOR / 'drivers/ShengHidInput/NativeHidInput.cpp',
    'donor/UniXNU-qvanise/package/QcomSmem.c': DONOR / 'package/QcomSmem.c',
    'donor/UniXNU-qvanise/package/QcomSmem.h': DONOR / 'package/QcomSmem.h',
    'donor/UniXNU-qvanise/package/QcomSmp2p.c': DONOR / 'package/QcomSmp2p.c',
    'donor/UniXNU-qvanise/package/QcomSmp2p.h': DONOR / 'package/QcomSmp2p.h',
    'donor/UniXNU-qvanise/package/QcomGlink.c': DONOR / 'package/QcomGlink.c',
    'donor/UniXNU-qvanise/package/QcomGlink.h': DONOR / 'package/QcomGlink.h',
    'donor/UniXNU-qvanise/package/GeniI2c.c': DONOR / 'package/GeniI2c.c',
    'donor/UniXNU-qvanise/package/GeniI2c.h': DONOR / 'package/GeniI2c.h',
    'donor/UniXNU-qvanise/package/QcomScm.h': DONOR / 'package/QcomScm.h',
}


def gh(method, endpoint, payload=None):
    cmd = ['gh', 'api', '-X', method, f'{API}/{endpoint}']
    if payload is not None:
        cmd += ['--input', '-']
    out = subprocess.run(cmd, input=json.dumps(payload) if payload is not None else None,
                         text=True, capture_output=True)
    if out.returncode != 0:
        raise SystemExit(f'gh api {method} {endpoint} failed: {out.stderr.strip()}')
    return json.loads(out.stdout) if out.stdout.strip() else {}


def main():
    remote = gh('GET', 'commits/main')
    tree_sha = remote['commit']['tree']['sha']
    entries = gh('GET', f'git/trees/{tree_sha}?recursive=1')['tree']
    existing = {e['path']: e['sha'] for e in entries if e['type'] == 'blob'}
    if all(existing.get(k) == hashlib_sha1(FILES[k]) for k in FILES):
        print('DONOR_ALREADY_IN_SYNC')
        return
    tree_entries = []
    for path, src in FILES.items():
        data = src.read_bytes()
        blob = gh('POST', 'git/blobs', {'content': base64.b64encode(data).decode(),
                                        'encoding': 'base64'})
        tree_entries.append({'path': path, 'mode': '100644', 'type': 'blob', 'sha': blob['sha']})
    tree = gh('POST', 'git/trees', {'base_tree': tree_sha, 'tree': tree_entries})
    commit = gh('POST', 'git/commits', {
        'message': 'Add minimal private donor sources for qvanise macOS build',
        'tree': tree['sha'], 'parents': [remote['sha']],
    })
    gh('PATCH', 'git/refs/heads/main', {'sha': commit['sha'], 'force': False})
    print('DONOR_PUSH_OK', commit['sha'][:7], 'files', len(tree_entries))


def hashlib_sha1(path):
    import hashlib
    h = hashlib.sha1()
    h.update(b'blob ' + str(path.stat().st_size).encode() + b'\0')
    h.update(path.read_bytes())
    return h.hexdigest()


if __name__ == '__main__':
    main()
