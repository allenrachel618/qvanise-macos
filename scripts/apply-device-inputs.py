#!/usr/bin/env python3
"""Apply real read-only NT01 hardware inputs into the repository configuration.

Reads:
  - device-inputs.txt produced by scripts/collect-device-inputs.sh
  - optional stock uefi.img (extracts vendor DXEs and records SHA-256 pins)
  - optional stock vendor_boot.img (extracts firmware DTB and validates map)

By default it runs in --dry-run mode unless --write is passed, so nothing is
overwritten accidentally. Never touches a connected device.
"""
from __future__ import annotations

import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def parse_userdata_gpt(text: str) -> tuple[int, int, int] | None:
    """Parse `sgdisk --print /dev/block/sda` for userdata first/last LBA + logical sector size."""
    sector_m = re.search(r'Sector size \(logical\):\s*(\d+)\s*bytes', text)
    lba_bytes = int(sector_m.group(1)) if sector_m else 4096
    for line in text.splitlines():
        m = re.match(r'\s*\d+\s+(\d+)\s+(\d+)\s+\S+\s+\S+\s+\S+\s+userdata\s*$', line)
        if m:
            return int(m.group(1)), int(m.group(2)), lba_bytes
    return None


def parse_splash_reg(text: str) -> tuple[int, int] | None:
    """Parse hex output of `xxd -p /proc/device-tree/reserved-memory/splash_region/reg`."""
    section = re.search(r'=== Reserved: splash_region reg ===\s*\n(?:#.*\n)?([0-9a-fA-F\s]+)', text)
    if not section:
        return None
    hex_str = re.sub(r'\s+', '', section.group(1))
    if len(hex_str) != 32:
        return None
    raw = bytes.fromhex(hex_str)
    addr = int.from_bytes(raw[0:8], 'big')
    size = int.from_bytes(raw[8:16], 'big')
    return (addr, size) if size > 0 else None


def parse_display_mode(text: str) -> tuple[int, int] | None:
    """Parse first WxH mode from `card0-DSI-1/modes`."""
    section = re.search(r'=== Display: DRM connectors ===(.*?)(?:\n=== |\Z)', text, re.S)
    if not section:
        return None
    m = re.search(r'\b(\d{3,5})x(\d{3,5})\b', section.group(1))
    return (int(m.group(1)), int(m.group(2))) if m else None


def parse_soc_type(text: str) -> int | None:
    """Infer LanaiPkg SOC_TYPE from core count and prime core max frequency (kHz)."""
    section = re.search(r'=== CPU: core count and max freq ===(.*?)(?:\n=== |\Z)', text, re.S)
    if not section:
        return None
    freqs = [int(m.group(1)) for m in re.finditer(r'cpu\d+\s+(\d+)', section.group(1))]
    if not freqs:
        return None
    peak = max(freqs)
    if len(freqs) == 6:
        return 3 if peak >= 3_200_000 else 1
    if peak >= 3_350_000:
        return 4  # SM8650-AC 3.40 GHz
    if peak >= 3_150_000:
        return 2  # SM8650-AB 3.30 GHz
    return 0  # SM8650-AA 3.00 GHz


def update_board_toml(path: Path, userdata: tuple[int, int, int] | None, splash: tuple[int, int] | None) -> list[str]:
    text = path.read_text(encoding='utf-8')
    notes = []
    if userdata:
        first_lba, last_lba, lba_bytes = userdata
        text = re.sub(r'(?m)^first_lba\s*=\s*\d+', f'first_lba = {first_lba}', text, count=1)
        text = re.sub(r'(?m)^last_lba\s*=\s*\d+', f'last_lba = {last_lba}', text, count=1)
        text = re.sub(r'(?m)^lba_bytes\s*=\s*\d+', f'lba_bytes = {lba_bytes}', text, count=1)
        notes.append(f'board.toml [userdata]: first_lba={first_lba} last_lba={last_lba} lba_bytes={lba_bytes}')
    if splash:
        addr, size = splash
        block = (
            '[[bootimg.dtb_node]]\n'
            'path = "/reserved-memory/splash_region"\n'
            'props = [\n'
            '  { name = "label", type = "s", value = "cont_splash_region" },\n'
            f'  {{ name = "reg", type = "x", value = ["0x0", "{addr:#x}", "0x0", "{size:#x}"] }},\n'
            ']\n'
        )
        if '[[bootimg.dtb_node]]' in text and 'splash_region' in text.split('[[bootimg.dtb_node]]', 1)[1][:120]:
            text = re.sub(r'(?s)\[\[bootimg\.dtb_node\]\].*?\]\n', block, text, count=1)
        else:
            text = re.sub(r'(?m)^# \[\[bootimg\.dtb_node\]\].*(?:\n#.*){0,5}\n?', block, text, count=1)
        notes.append(f'board.toml splash_region: addr={addr:#x} size={size:#x}')
    path.write_text(text, encoding='utf-8', newline='\n')
    return notes


def update_dts(path: Path, splash: tuple[int, int] | None) -> list[str]:
    if not splash:
        return []
    addr, size = splash
    text = path.read_text(encoding='utf-8')
    node = (
        f'        splash_region: framebuffer@{addr:x} {{\n'
        '            label = "cont_splash_region";\n'
        f'            reg = <0 {addr:#x} 0 {size:#x}>;\n'
        '            no-map;\n'
        '        };\n'
    )
    if 'splash_region:' in text:
        text = re.sub(r'(?s)\s+splash_region: framebuffer@[0-9a-fA-F]+\s*\{.*?\};\n', '\n' + node, text, count=1)
    else:
        text = re.sub(r'(reserved-memory\s*\{[^}]*ranges;\s*)', r'\1\n' + node, text, count=1)
    path.write_text(text, encoding='utf-8', newline='\n')
    return [f'dts/nt01.dts splash_region: {addr:#x} + {size:#x}']


def update_dsc(path: Path, mode: tuple[int, int] | None, soc_type: int | None) -> list[str]:
    text = path.read_text(encoding='utf-8')
    notes = []
    if mode:
        w, h = mode
        text = re.sub(r'(PcdFrameBufferWidth\|)\d+', rf'\g<1>{w}', text, count=1)
        text = re.sub(r'(PcdFrameBufferHeight\|)\d+', rf'\g<1>{h}', text, count=1)
        notes.append(f'nt01.dsc framebuffer: {w}x{h}x32')
    if soc_type is not None:
        text = re.sub(r'(?m)^(\s*SOC_TYPE\s*=\s*)\d+', rf'\g<1>{soc_type}', text, count=1)
        notes.append(f'nt01.dsc SOC_TYPE={soc_type}')
    path.write_text(text, encoding='utf-8', newline='\n')
    return notes


def record_proprietary_hashes(uefi: Path, prop_file: Path) -> int:
    binaries = uefi / 'Binaries/nt01'
    if not binaries.is_dir():
        return 0
    entries = []
    for p in sorted(binaries.rglob('*')):
        if p.is_file():
            rel = p.relative_to(uefi).as_posix()
            entries.append(f'{rel}|{sha256_file(p)}')
    header = [line for line in prop_file.read_text(encoding='utf-8').splitlines() if line.startswith('#') or not line.strip()]
    prop_file.write_text('\n'.join(header + [''] + entries) + '\n', encoding='utf-8', newline='\n')
    return len(entries)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--inputs', type=Path, default=None, help='device-inputs.txt from collect-device-inputs.sh')
    parser.add_argument('--uefi-img', type=Path, default=None, help='stock NT01 uefi.img partition dump')
    parser.add_argument('--vendor-boot', type=Path, default=None, help='stock NT01 vendor_boot.img partition dump')
    parser.add_argument('--uefi', type=Path, default=None, help='uefi-nt01 checkout path')
    parser.add_argument('--dtb-tree', type=int, default=None, help='DTB index inside vendor_boot.img')
    parser.add_argument('--write', action='store_true', help='apply parsed values to repository files')
    args = parser.parse_args()

    userdata = splash = mode = soc_type = None
    if args.inputs:
        if not args.inputs.is_file():
            raise SystemExit(f'inputs file not found: {args.inputs}')
        text = args.inputs.read_text(encoding='utf-8', errors='replace')
        userdata = parse_userdata_gpt(text)
        splash = parse_splash_reg(text)
        mode = parse_display_mode(text)
        soc_type = parse_soc_type(text)
        print('Parsed from device-inputs.txt:')
        print(f'  userdata GPT : {userdata}')
        print(f'  splash_region: {(hex(splash[0]), hex(splash[1])) if splash else None}')
        print(f'  panel mode   : {mode}')
        print(f'  SOC_TYPE     : {soc_type}')

    if not args.write:
        print('\nDry-run only. Re-run with --write to update board.toml, dts/nt01.dts, nt01.dsc, and extract vendor files.')
        return 0

    notes = []
    if args.inputs:
        notes += update_board_toml(REPO / 'board.toml', userdata, splash)
        notes += update_dts(REPO / 'dts/nt01.dts', splash)
        notes += update_dsc(REPO / 'firmware/Platforms/ZTE/nt01Pkg/nt01.dsc', mode, soc_type)

    if args.uefi_img and args.uefi:
        subprocess.run([
            sys.executable, str(HERE / 'extract-uefi-drivers.py'),
            '--image', str(args.uefi_img), '--layout', str(args.uefi), '--require',
        ], check=True)
        count = record_proprietary_hashes(args.uefi, REPO / 'proprietary-files.txt')
        notes.append(f'proprietary-files.txt: recorded {count} SHA-256 entries')

    if args.vendor_boot and args.uefi:
        dtb_out = args.uefi / 'Resources/DTBs/nt01.dtb'
        dtb_out.parent.mkdir(parents=True, exist_ok=True)
        cmd = [sys.executable, str(HERE / 'extract-firmware-dtb.py'), '--vendor-boot', str(args.vendor_boot), '--output', str(dtb_out)]
        if args.dtb_tree is not None:
            cmd += ['--tree', str(args.dtb_tree)]
        subprocess.run(cmd, check=True)
        notes.append(f'extracted firmware DTB -> {dtb_out}')
        subprocess.run([sys.executable, str(HERE / 'check-memory-map.py'), '--dtb', str(dtb_out), '-v'], check=True)

    print('\nApplied:')
    for n in notes:
        print('  -', n)
    print('\nNote: Review and replace MemoryMapLib.c reservation descriptors if check-memory-map.py flags any NT01-specific carveouts, then remove `#define NT01_MEMORY_MAP_TEMPLATE 1`.')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
