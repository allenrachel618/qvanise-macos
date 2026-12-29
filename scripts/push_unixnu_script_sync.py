#!/usr/bin/env python3
"""Sync the local UniXNU working-tree modifications of the qvanise kernel build
scripts into the private GitHub mirror main branch via api.github.com.

The private mirror was created from committed HEAD only, so uncommitted local
edits (SourceIsolatedRoot.cpp wiring, self-test object pruning, ptrauth flag)
were missing on the runner. Never prints GH_TOKEN.
"""
import base64
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

SRC = Path('/home/rog/projects/UniXNU')
TOKEN = Path('/mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/private/gh-token.txt').read_text().strip()
OWNER = 'allenrachel618'
REPO = 'UniXNU'
API = f'repos/{OWNER}/{REPO}'
FILES = (
    'scripts/build-sheng-source-storage.py',
    'scripts/build-xnu-4k-baseline.sh',
    'scripts/unixnu/kernel.py',
)


def gh(method, endpoint, payload=None):
    cmd = ['gh', 'api', '-X', method, f'{API}/{endpoint}']
    if payload is not None:
        cmd += ['--input', '-']
    out = subprocess.run(
        cmd,
        input=json.dumps(payload) if payload is not None else None,
        text=True,
        capture_output=True,
        env={**os.environ, 'GH_TOKEN': TOKEN},
    )
    if out.returncode != 0:
        raise SystemExit(f'gh api {method} {endpoint} failed: {out.stderr.strip()}')
    return json.loads(out.stdout) if out.stdout.strip() else {}


def blob_sha(path):
    data = path.read_bytes()
    h = hashlib.sha1()
    h.update(b'blob ' + str(len(data)).encode() + b'\0')
    h.update(data)
    return h.hexdigest()


def main():
    check_only = '--check' in sys.argv[1:]
    remote = gh('GET', 'commits/main')
    tree_sha = remote['commit']['tree']['sha']
    entries = gh('GET', f'git/trees/{tree_sha}?recursive=1')['tree']
    existing = {e['path']: e['sha'] for e in entries if e['type'] == 'blob'}
    changed = []
    tree_entries = []
    for rel in FILES:
        src = SRC / rel
        if not src.is_file():
            raise SystemExit(f'missing local file: {src}')
        if existing.get(rel) == blob_sha(src):
            continue
        if check_only:
            changed.append(rel)
            continue
        data = src.read_bytes()
        blob = gh('POST', 'git/blobs', {
            'content': base64.b64encode(data).decode(),
            'encoding': 'base64',
        })
        mode = '100755' if os.access(src, os.X_OK) else '100644'
        tree_entries.append({'path': rel, 'mode': mode, 'type': 'blob', 'sha': blob['sha']})
        changed.append(rel)
    if check_only:
        if changed:
            raise SystemExit('UNIXNU_MIRROR_OUT_OF_SYNC: ' + ', '.join(changed))
        print('UNIXNU_MIRROR_IN_SYNC')
        return
    if not tree_entries:
        print('UNIXNU_SCRIPTS_ALREADY_IN_SYNC')
        return
    tree = gh('POST', 'git/trees', {'base_tree': tree_sha, 'tree': tree_entries})
    commit = gh('POST', 'git/commits', {
        'message': 'Sync qvanise 16K macOS storage/baseline/kernel build fixes for CI',
        'tree': tree['sha'],
        'parents': [remote['sha']],
    })
    gh('PATCH', 'git/refs/heads/main', {'sha': commit['sha'], 'force': False})
    print('UNIXNU_SCRIPTS_SYNC_OK', commit['sha'][:7], 'files', changed)


if __name__ == '__main__':
    main()
