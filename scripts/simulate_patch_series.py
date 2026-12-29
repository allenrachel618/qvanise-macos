#!/usr/bin/env python3
"""Local dry-run of the qvanise macOS effective XNU patch series."""
import subprocess
import sys
from pathlib import Path

TMP = Path('/tmp/qvanise_patch_sim')
ROOT = Path('/home/rog/projects/UniXNU')
DEV = Path('/home/rog/projects/macos-qvanise/qvanise-macos')
ARCH = ROOT / 'profiles/arch/arm64e'
OS = ROOT / 'profiles/os/macos-27.3-26C5035r'
SOC = ROOT / 'out/feeds/UniXNU-sm8650-common-0d4772a0'


def lines(p):
    return [l.strip() for l in p.read_text().splitlines()
            if l.strip() and not l.strip().startswith('#')]


def main():
    patches = []
    arch_series = ARCH / 'patches/xnu/series'
    for e in lines(arch_series):
        pref, sep, rel = e.partition(':')
        patches.append(((ARCH / rel) if sep and pref == 'arch'
                        else (arch_series.parent / e)).resolve())
    for e in lines(DEV / 'patches/xnu/soc-series'):
        if e.startswith('soc:'):
            patches.append((SOC / e.split(':', 1)[1]).resolve())
        else:
            patches.append((DEV / 'patches/xnu' / e).resolve())
    os_series = OS / 'patches/xnu/series'
    for e in lines(os_series):
        pref, sep, rel = e.partition(':')
        if sep and pref in ('arch', 'soc', 'os', 'device'):
            base = {'arch': ARCH, 'soc': SOC, 'os': OS, 'device': DEV}[pref]
            patches.append((base / rel).resolve())
        else:
            patches.append((os_series.parent / e).resolve())
    print('TOTAL_PATCHES', len(patches))
    for i, p in enumerate(patches, 1):
        if not p.is_file():
            print('MISSING', i, p)
            return 1
        r = subprocess.run(['git', '-C', str(TMP), 'apply', '--check', str(p)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print('FAIL', i, p.name, r.stderr.strip()[:500])
            return 1
        subprocess.run(['git', '-C', str(TMP), 'apply', str(p)],
                       check=True, capture_output=True)
    print('ALL_PATCHES_APPLIED_OK', len(patches))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
