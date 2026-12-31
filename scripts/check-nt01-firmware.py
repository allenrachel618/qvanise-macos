#!/usr/bin/env python3
"""Preflight the uefi-nt01 Mu-Silicium platform package before EDK II runs.

board.toml [firmware] lists this as a preflight script, so
`./unixnu build firmware --uefi <dir>` runs it first and fails here rather than
deep inside a C build. `--skip-preflight` bypasses it.

It checks three things, in the order they are likely to be wrong:

  1. the Mu-Silicium checkout and the platform files this board adds
  2. that the device configuration agrees with board.toml, since firmware.py
     reads uefi_fd.base and uefi_fd.size from one and bootimg.py reads the boot
     image parameters from the other
  3. the vendor DXE drivers, which are extracted from the device firmware and
     cannot be redistributed

The vendor set is allowed to be incomplete at this stage: missing drivers are
reported and the check still passes, because the firmware will not boot until
they are present but it will build, and a build is what this check gates. Use
--require-vendors to make them fatal.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
import tomllib
from pathlib import Path

def active_include_lines(path: Path, defines: dict[str, int]) -> list[str]:
    """Evaluate simple !if / !else / !endif blocks against DSC integer defines."""
    keep = [True]
    out: list[str] = []
    for line in path.read_text(encoding='utf-8').splitlines():
        word = line.strip()
        if word.startswith('!if'):
            match = re.fullmatch(r'!if\s+\$\((\w+)\)\s*==\s*(\d+)', word)
            if not match or match.group(1) not in defines:
                keep.append(keep[-1])
            else:
                keep.append(keep[-1] and defines[match.group(1)] == int(match.group(2)))
        elif word == '!else':
            if len(keep) > 1:
                keep[-1] = keep[-2] and not keep[-1]
        elif word == '!endif':
            if len(keep) > 1:
                keep.pop()
        elif keep[-1]:
            out.append(line)
    return out


def dsc_vendor_switches(uefi: Path, device: Path) -> dict[str, int]:
    """Read NT01_VENDOR_HW / USE_CUSTOM_DISPLAY_DRIVER integer defines from nt01.dsc."""
    values = {'NT01_VENDOR_HW': 1, 'USE_CUSTOM_DISPLAY_DRIVER': 0}
    for candidate in (uefi / 'Platforms/ZTE/nt01Pkg/nt01.dsc',
                      device / 'firmware/Platforms/ZTE/nt01Pkg/nt01.dsc'):
        if not candidate.is_file():
            continue
        parsed = parse_edk2_defines(candidate)
        for key in ('NT01_VENDOR_HW', 'USE_CUSTOM_DISPLAY_DRIVER'):
            if key in parsed and parsed[key].isdigit():
                values[key] = int(parsed[key])
        break
    return values


def vendor_drivers(uefi: Path, device: Path) -> list[str] | None:
    """The active vendor modules the firmware needs, read from the platform's includes.

    Evaluates NT01_VENDOR_HW / USE_CUSTOM_DISPLAY_DRIVER conditionals from nt01.dsc
    so NT01_VENDOR_HW = 0 (Mu/Silicium-only mode) does not require stock DXEs.
    """
    defines = dsc_vendor_switches(uefi, device)
    for candidate in (uefi / 'Platforms/ZTE/nt01Pkg/Include',
                      device / 'firmware/Platforms/ZTE/nt01Pkg/Include'):
        if not candidate.is_dir():
            continue
        out = []
        for include in sorted(candidate.glob('*.inc')):
            for line in active_include_lines(include, defines):
                stripped = line.strip()
                if not stripped.startswith('INF Binaries/'):
                    continue
                relative = stripped.split('INF ', 1)[1].strip()
                marker = 'Binaries/nt01/'
                if marker in relative and relative.split(marker, 1)[1] not in out:
                    out.append(relative.split(marker, 1)[1])
        return out
    return None

# Modules the UniXNU boot chain needs, on top of the vendor set.
UNIXNU_MODULES = (
    'UniXNUPkg/Application/UniXNU/UniXNU.inf',
    'UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf',
    'UniXNUPkg/Driver/UniXNURamDiskDxe/UniXNURamDiskDxe.inf',
    'DarwinBootPkg/Driver/DarwinBoot.inf',
)

HERE = Path(__file__).resolve()


class Check:
    def __init__(self) -> None:
        self.problems: list[str] = []
        self.notes: list[str] = []

    def require(self, condition: bool, message: str) -> None:
        if not condition:
            self.problems.append(message)

    def note(self, message: str) -> None:
        self.notes.append(message)


def parse_edk2_defines(path: Path) -> dict[str, str]:
    """The [Defines] block of a DSC, unquoted, comments stripped."""
    values: dict[str, str] = {}
    in_defines = False
    for line in path.read_text(encoding='utf-8').splitlines():
        stripped = line.strip()
        if stripped.startswith('['):
            in_defines = stripped.lower() == '[defines]'
            continue
        if not in_defines or not stripped or stripped.startswith('#'):
            continue
        stripped = stripped.split('#', 1)[0].strip()
        if '=' not in stripped:
            continue
        key, _, value = stripped.partition('=')
        values[key.strip()] = value.strip().strip('"')
    return values


def check_layout(uefi: Path, check: Check) -> Path | None:
    for required in ('Resources/Scripts/mkbootimg.py', 'BootShim/BootShim.S', 'Silicon/Silicium'):
        check.require((uefi / required).exists(), f'{uefi} is missing {required}; it is not a Mu-Silicium checkout')
    pkg = uefi / 'Platforms/ZTE/nt01Pkg'
    for required in ('nt01.dsc', 'nt01.fdf'):
        check.require((pkg / required).is_file(), f'{pkg / required} missing')
    for required in ('Library/MemoryMapLib/MemoryMapLib.inf', 'Library/ConfigurationMapLib/ConfigurationMapLib.inf'):
        check.require((pkg / required).is_file(), f'{pkg / required} missing')
    include = pkg / 'Include'
    for required in ('APRIORI.inc', 'DXE.inc', 'RAW.inc'):
        check.require((include / required).is_file(), f'{include / required} missing')
    return pkg if (pkg / 'nt01.dsc').is_file() else None


def check_agreement(uefi: Path, device: Path, check: Check) -> None:
    config_path = uefi / 'Resources/Configs/nt01.toml'
    board_path = device / 'board.toml'
    if not config_path.is_file():
        check.problems.append(f'{config_path} missing')
        return
    config = tomllib.loads(config_path.read_text(encoding='utf-8'))
    fd = config.get('uefi_fd', {})
    check.require(isinstance(fd.get('base'), int), 'uefi_fd.base is not an integer')
    check.require(isinstance(fd.get('size'), int), 'uefi_fd.size is not an integer')

    if not board_path.is_file():
        check.problems.append(f'{board_path} missing')
        return
    board = tomllib.loads(board_path.read_text(encoding='utf-8'))
    firmware = board.get('firmware', {})
    check.require(firmware.get('config') == 'nt01', 'board.toml firmware.config is not nt01')

    expected_fd = firmware.get('fd', '')
    match = re.match(r'Build/(\w+)/\{target\}_CLANGPDB/FV/SILICIUM_UEFI\.fd', expected_fd)
    check.require(bool(match), f'board.toml firmware.fd is not the Mu-Silicium FD layout: {expected_fd}')

    dsc = firmware.get('dsc', '')
    check.require(dsc == 'Platforms/ZTE/nt01Pkg/nt01.dsc',
                  f'board.toml firmware.dsc is {dsc}, expected Platforms/ZTE/nt01Pkg/nt01.dsc')

    if match and (uefi / dsc).is_file():
        text = (uefi / dsc).read_text(encoding='utf-8')
        defines = parse_edk2_defines(uefi / dsc)
        output = defines.get('OUTPUT_DIRECTORY', '')
        check.require(output == f'Build/{match.group(1)}',
                      f'DSC OUTPUT_DIRECTORY is {output}, which does not match board.toml firmware.fd')
        check.require(defines.get('FLASH_DEFINITION') == 'nt01Pkg/nt01.fdf',
                      'DSC FLASH_DEFINITION is not nt01Pkg/nt01.fdf')
        check.require(defines.get('PLATFORM_NAME') == 'nt01', 'DSC PLATFORM_NAME is not nt01')
        # The SoC package is the one line that is easy to get wrong: NT01 is
        # SM8650 "Lanai", not SM8550 "Kailua" like the board this package was
        # derived from. Match the include itself, not the bare name — a bare
        # substring also matches KailuaPkg misreadings and other package names.
        soc_include = re.search(r'^\s*!include\s+(\S*Pkg/\S+\.dsc\.inc)', text, re.MULTILINE)
        check.require(soc_include is not None, 'DSC has no SoC package include')
        if soc_include is not None:
            check.require(soc_include.group(1) == 'LanaiPkg/LanaiPkg.dsc.inc',
                          f'DSC includes {soc_include.group(1)}, expected LanaiPkg/LanaiPkg.dsc.inc')
        check.require(defines.get('SOC_TYPE') in ('0', '1', '2', '3', '4'),
                      f'DSC SOC_TYPE is {defines.get("SOC_TYPE")!r}, expected 0..4 (LanaiPkg SM8650 variant)')

    # The Mu-Silicium config records what the ABL requires; board.toml records
    # what unixnu bootimg actually packs. bootimg.py merges DEFAULTS, then this
    # config, then board.toml [bootimg.image], so board.toml wins and the two
    # deliberately differ. Check both and say which one applies, rather than
    # asserting an equality that does not hold.
    header = config.get('boot_image', {}).get('header_version')
    check.require(header == 4, f'boot_image.header_version is {header}, expected 4 for the NT01 ABL')
    packed = board.get('bootimg', {}).get('image', {}).get('header_version')
    check.require(packed is not None, 'board.toml [bootimg.image] has no header_version')
    if header is not None and packed is not None and header != packed:
        check.note(f'boot image header: the ABL requires {header}, board.toml packs {packed} '
                   f'(board.toml wins; see its header-version note)')

    # The FD is compiled into BootShim and checked again when bootimg packs, so a
    # size that is not a whole number of 0x1000 blocks fails late and obscurely.
    size = fd.get('size')
    if isinstance(size, int):
        check.require(size > 0 and size % 0x1000 == 0, f'uefi_fd.size {size:#x} is not a whole number of 4 KiB blocks')


def check_modules(uefi: Path, pkg: Path, check: Check) -> None:
    dsc_text = (pkg / 'nt01.dsc').read_text(encoding='utf-8') if (pkg / 'nt01.dsc').is_file() else ''
    fdf_text = (pkg / 'nt01.fdf').read_text(encoding='utf-8') if (pkg / 'nt01.fdf').is_file() else ''
    for module in UNIXNU_MODULES:
        check.require(module in dsc_text, f'{module} is not in the DSC [Components]')
        check.require(module in fdf_text, f'{module} is not in the FDF firmware volume')
    for mapping in ('HobLib|MdePkg/Library/DxeHobLib/DxeHobLib.inf',
                    'FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf'):
        check.require(mapping in dsc_text, f'{mapping} is not mapped; UniXNURamDiskDxe needs it')


def check_vendors(uefi: Path, device: Path, check: Check, require: bool) -> None:
    root = uefi / 'Binaries/nt01'
    drivers = vendor_drivers(uefi, device)
    if drivers is None:
        check.problems.append('the platform Include/ directory is missing, so the vendor set is unknown')
        return
    if not drivers:
        check.note('vendor DXE drivers: 0 required (NT01_VENDOR_HW = 0, Mu/Silicium drivers only)')
        return
    present = [driver for driver in drivers if (root / driver).is_file()]
    missing = [driver for driver in drivers if driver not in present]
    check.note(f'vendor DXE drivers: {len(present)}/{len(drivers)} present under {root}')
    for driver in missing:
        message = f'vendor driver missing: {driver}'
        if require:
            check.problems.append(message)
        else:
            check.note(f'  {message}')
    if missing and not require:
        check.note('  these come from the device firmware package and cannot be redistributed;')
        check.note('  run scripts/extract-files.py to collect them, then rerun with --require-vendors')


def is_mu_silicium(path: Path) -> bool:
    return (path / 'Resources/Scripts/mkbootimg.py').is_file() and (path / 'BootShim/BootShim.S').is_file()


def find_uefi(explicit: Path | None, device: Path) -> Path | None:
    """Locate the Mu-Silicium checkout.

    firmware.py runs a preflight with no arguments and the assembled tree as the
    working directory, so the path is not handed over; --uefi and UNIXNU_UEFI
    cover the case where it is. Otherwise the documented layout is
    `--uefi ../uefi-<device>` beside either checkout, so walk up from both and
    look there.
    """
    if explicit and explicit.is_dir():
        return explicit
    env = os.environ.get('UNIXNU_UEFI')
    if env and Path(env).expanduser().is_dir():
        return Path(env).expanduser()
    for start in (Path.cwd(), device):
        for parent in [start, *start.parents]:
            candidate = parent / 'uefi-nt01'
            if is_mu_silicium(candidate):
                return candidate
    return None


def find_device(explicit: Path | None) -> Path | None:
    """Locate the device repository.

    Same reason as find_uefi: the preflight runs from the assembled tree, where
    HERE.parents[1] is the tree and not the repository. board.toml is the thing
    being checked against, so look for it beside either checkout.
    """
    for candidate in (explicit, HERE.parents[1]):
        if candidate and (candidate / 'board.toml').is_file():
            return candidate
    for start in (Path.cwd(), HERE):
        for parent in [start, *start.parents]:
            for name in ('UniXNU-nt01', 'UniXNU-NT01', '.'):
                candidate = parent / name
                if (candidate / 'board.toml').is_file() and (candidate / 'porting.toml').is_file():
                    return candidate
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--uefi', type=Path, default=None,
                        help='the Mu-Silicium checkout; or UNIXNU_UEFI, or found beside either checkout')
    parser.add_argument('--device', type=Path, default=None,
                        help='this device repository; found beside either checkout if omitted')
    parser.add_argument('--require-vendors', action='store_true',
                        help='fail when a vendor DXE driver is missing')
    args = parser.parse_args()

    device = find_device(args.device.expanduser() if args.device else None)
    uefi = find_uefi(args.uefi.expanduser() if args.uefi else None, device or HERE.parents[1])
    if uefi is None:
        print('check-nt01-firmware: cannot find the Mu-Silicium checkout; '
              'pass --uefi, set UNIXNU_UEFI, or put uefi-nt01 beside the build', file=sys.stderr)
        return 2
    if device is None:
        print('check-nt01-firmware: cannot find the device repository; pass --device', file=sys.stderr)
        return 2

    check = Check()
    pkg = check_layout(uefi, check)
    if pkg is not None:
        check_agreement(uefi, device, check)
        check_modules(uefi, pkg, check)
    memmap = pkg / 'Library/MemoryMapLib/MemoryMapLib.c'
    if memmap.is_file() and 'NT01_MEMORY_MAP_TEMPLATE' in memmap.read_text(encoding='utf-8'):
        check.note('WARNING: MemoryMapLib.c is still the SM8650 Lanai baseline template; '
                   'verify against NT01 vendor_boot.img before booting on hardware.')
    check_vendors(uefi, device, check, args.require_vendors)

    for note in check.notes:
        print(note)
    if check.problems:
        for problem in check.problems:
            print(f'check-nt01-firmware: {problem}', file=sys.stderr)
        print(f'check-nt01-firmware: {len(check.problems)} problem(s)', file=sys.stderr)
        return 1
    print(f'check-nt01-firmware: {uefi} is consistent with board.toml')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
