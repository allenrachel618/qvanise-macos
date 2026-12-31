#!/usr/bin/env python3
"""Offline consistency check for the UniXNU-nt01 device repository."""
from __future__ import annotations

import py_compile
import re
import sys
import tomllib
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]


def main() -> int:
    errors: list[str] = []
    warnings: list[str] = []

    def require(cond: bool, msg: str) -> None:
        if not cond:
            errors.append(msg)

    # 1. Validate TOML files
    toml_files = [
        REPO / 'board.toml',
        REPO / 'feeds.toml',
        REPO / 'porting.toml',
        REPO / 'configs/companion-pins.toml',
        REPO / 'package/unixnu.toml',
        REPO / 'package/Kit.toml',
        REPO / 'firmware/Resources/Configs/nt01.toml',
    ]
    parsed: dict[Path, dict] = {}
    for tf in toml_files:
        if not tf.is_file():
            errors.append(f'missing TOML file: {tf.relative_to(REPO)}')
            continue
        try:
            parsed[tf] = tomllib.loads(tf.read_text(encoding='utf-8'))
        except tomllib.TOMLDecodeError as exc:
            errors.append(f'invalid TOML {tf.relative_to(REPO)}: {exc}')

    board = parsed.get(REPO / 'board.toml', {})
    if board:
        require(board.get('schema_version') == 2, 'board.toml schema_version must be 2')
        b = board.get('board', {})
        require(b.get('name') == 'nt01', 'board.name must be nt01')
        require(b.get('soc') == 'SM8650', 'board.soc must be SM8650')
        require(b.get('os_profile') == 'macos-27.3-26C5035r', 'board.os_profile mismatch')
        k = board.get('kernel', {})
        defcfg = REPO / 'configs' / k.get('defconfig', '')
        require(defcfg.is_file(), f'kernel.defconfig missing: {defcfg}')
        kargs = ' '.join(board.get('payload', {}).get('kernel_args', []))
        require(len(kargs) < 1000, f'kernel_args length {len(kargs)} >= 1000 bytes')
        ud = board.get('userdata', {})
        if ud.get('first_lba', 0) == 0 or ud.get('last_lba', 0) == 0:
            warnings.append('userdata GPT bounds are still placeholder zeros (run scripts/collect-device-inputs.sh before flashing)')
        if not board.get('bootimg', {}).get('dtb_node'):
            warnings.append('bootimg.dtb_node splash_region not populated yet (required before hardware boot)')
        fw = board.get('firmware', {})
        for pf in fw.get('preflight', []):
            script_rel = pf.split()[0]
            if script_rel.startswith('device:'):
                script_rel = script_rel[len('device:'):]
            require((REPO / script_rel).is_file(), f'firmware.preflight missing: {script_rel}')
        dt_src = board.get('device_tree', {}).get('source', '')
        if dt_src.startswith('device:'):
            require((REPO / dt_src[len('device:'):]).is_file(), f'device_tree.source missing: {dt_src}')

    # 2. Check staged firmware package GUID uniqueness against NX729J/NX769J
    dsc = REPO / 'firmware/Platforms/ZTE/nt01Pkg/nt01.dsc'
    fdf = REPO / 'firmware/Platforms/ZTE/nt01Pkg/nt01.fdf'
    memmap = REPO / 'firmware/Platforms/ZTE/nt01Pkg/Library/MemoryMapLib/MemoryMapLib.c'
    for p in (dsc, fdf, memmap):
        require(p.is_file(), f'missing staged firmware file: {p.relative_to(REPO)}')
    if dsc.is_file():
        dsc_text = dsc.read_text(encoding='utf-8')
        require('DF09B1B0' not in dsc_text, 'nt01.dsc reuses nx729jPkg PLATFORM_GUID')
        require('F57D1EE0' not in dsc_text, 'nt01.dsc reuses nx769jPkg PLATFORM_GUID')
        require('!include LanaiPkg/LanaiPkg.dsc.inc' in dsc_text, 'nt01.dsc must include LanaiPkg/LanaiPkg.dsc.inc')
        require('KailuaPkg' not in dsc_text, 'nt01.dsc must not include KailuaPkg (SM8550)')
        for mod in (
            'UniXNUPkg/Application/UniXNU/UniXNU.inf',
            'UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf',
            'UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf',
            'DarwinBootPkg/Driver/DarwinBoot.inf',
        ):
            require(mod in dsc_text, f'{mod} missing from nt01.dsc')
            if fdf.is_file():
                require(mod in fdf.read_text(encoding='utf-8'), f'{mod} missing from nt01.fdf')
    if memmap.is_file() and 'NT01_MEMORY_MAP_TEMPLATE' in memmap.read_text(encoding='utf-8'):
        warnings.append('MemoryMapLib.c is still the SM8650 Lanai baseline template (verify against NT01 vendor_boot.img)')

    # 3. Check pins are valid 40-char hex SHAs
    pins = parsed.get(REPO / 'configs/companion-pins.toml', {}).get('companion', {})
    for name in ('unixnu', 'uefi', 'sm8550'):
        sha = pins.get(name, {}).get('commit', '')
        require(bool(re.fullmatch(r'[0-9a-f]{40}', sha)), f'invalid companion pin for {name}: {sha!r}')

    # 4. Syntax-check every Python script in scripts/
    for py in sorted((REPO / 'scripts').glob('*.py')):
        try:
            py_compile.compile(str(py), doraise=True)
        except py_compile.PyCompileError as exc:
            errors.append(f'py_compile failed for {py.name}: {exc}')

    # 5. Check required repo scaffolding
    for rel in ('scripts/package.sh', 'patches/xnu/series', 'proprietary-files.txt', '.github/workflows/build-macos.yml'):
        require((REPO / rel).is_file(), f'missing required file: {rel}')

    for w in warnings:
        print(f'WARN: {w}')
    for e in errors:
        print(f'ERROR: {e}', file=sys.stderr)
    print(f'check-repository: {len(errors)} error(s), {len(warnings)} warning(s)')
    return 1 if errors else 0


if __name__ == '__main__':
    raise SystemExit(main())
