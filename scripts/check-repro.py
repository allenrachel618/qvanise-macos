#!/usr/bin/env python3
"""Offline reproducibility gate for the NT01 macOS 27.3 device repository.

Runs on any OS with Python 3.8+ (no macOS/Xcode needed). Verifies that the
repository itself contains the complete display/audio/keystore/BT sources,
the pinned upstream patch series, the board boot arguments matching the v9c
release, the tooling and the documentation required for a no-Mac rebuild.

Exit code 0 and a final CHECK_REPRO_OK line on success.
"""
from __future__ import annotations

import hashlib
import importlib.util
import os
import re
import sys
import tempfile
import types
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
FAILS = []
PASSES = []


def ok(cond, label):
    if cond:
        PASSES.append(label)
        print(f"PASS {label}")
    else:
        FAILS.append(label)
        print(f"FAIL {label}")


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


try:
    import tomllib
except ModuleNotFoundError:  # Python < 3.11
    tomllib = None


def load_toml(path: Path):
    if tomllib is not None:
        return tomllib.loads(path.read_text(encoding="utf-8"))
    # minimal fallback: tokens + pins are checked textually below
    return None


V9C_ARGS = [
    'serial=3', 'debug=0x14e', 'vc-text=1', 'kt_fixed_zones=120', '-no_slto_panic',
    'use_contiguous_hint=0', 'vm_compression_limit=163840', 'smp=1', 'armcpu-edge=1',
    'armcpu-spi-ipi=1', 'armcpu-self-ipi=1', 'no-lc=1', 'uefi-watchdog=1',
    'offline-mobile-graphics-load=1', 'offline-legacy-register=1', 'offline-legacy-gop=1',
    'offline-legacy-unit-scale=2', 'offline-legacy-pm=1', 'offline-legacy-validate=1',
    'offline-legacy-transfer=1', 'offline-legacy-cpu-present=1', 'offline-legacy-phase=4',
    'offline-key-events=1', 'fb-rotate=0', 'fb-ignore-dst=1', 'fb-full-only=0',
    'vsync=120', 'vsync-fixed=1', 'fb-half=2', 'ca-triple-buffer=1', 'aks=1', 'aks-sls=3',
    'aks-data-identity=2', 'aks-screen-lock=0', 'apfs-boot-shim=1', 'timebase-hz=24000000',
    'ethernet=1', 'gpu-power=9', 'gpu-metal=1', 'gpu-addon=1', 'fb-gpu=1', 'fb-bgra=1',
    'gpu-preempt=0', 'touch=4', 'backlight=1', 'buttons=1', 'usb=2', 'battery=1',
    'native-source-storage=1', 'native-ufs-root=1', 'root-partition=unixnu-root',
    'data-partition=unixnu-data', 'data-persist=2', 'autoreset=0', '-no_panic_reset',
    'adsp=2', 'wifi=3', 'cpufreq=4', 'thermal=1', 'wifi-aj=2', 'bluetooth=1', 'audio=2',
    'dpu=2', 'dpu-scanout=2',
]

EXPECTED_SHA = {
    'drivers/GopFramebuffer/NativeLegacyDisplay.cpp': 'cc5c7439f72b527bc2c69c2be11471dfb9f0b8881352b3b4885e135a39c6d008',
    'drivers/GopFramebuffer/NativeGOPPresenter.cpp': 'c95091d206c590edb21f575d43d9d366d862fb5d255a1498cc05d86c5b092e98',
    'drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp': 'c12a09fbfa8cb34f2af70c9bd7f648bf8a3a43b6a253f8b58de3a117f6f13c24',
    'package/Nt01DisplayProbe.cpp': '5371d3de94d244f19365f2eba1e600e3260a3cc6f40f1227311a674ab4228007',
    'scripts/build-nt01-drivers-27.py': '6ad1bcf980054eef8719d6c7478a960d2565de3be8da21b50007d5e4731268f7',
    'drivers/BaaCompat/BaaCompat.mm': '8f4114ef3e725baf9885155927cab653c222443ff51b329f0f22efa59aab9186',
    'userland/audio-hal/src/NT01AudioHAL.c': '01eb165cfaa6c0175ff2a4bf6cec6d07f8281eac07007a52f48da7a6276c98da',
    'userland/audio-hal/src/AudioHALProbe.c': '5fe277f843cfdeccf0c31b5d74c22c4129faa7e29ced63a53a9dd942ce5661e0',
    'userland/audio-hal/Info.plist': 'd6507144c729ce8a06f997888c04c7275912eb1fb64a2b33451105b218191bcb',
    'tools/nt01-rot.m': 'e253eca1af2fb876c5cbb6dcf714081ad2c39fa048c91dbd2ee981c003bddb30',
    'firmware/nt01/novatek_ts_fw.bin': '9d50047d32f26cf5840f398cff59402f46c8553ef310df4381fa3f002914966a',
    'firmware/nt01/gpu/gmu_gen70900.bin': '9685f62c42543befcaee68d25355e16bf55cdb0d573bddcc9f6633f59eec3f72',
    'firmware/nt01/gpu/gen70900_sqe.fw': 'f756bafe5f69a87161c7c53385386374a791861a574c244e845baba677993842',
    'firmware/nt01/gpu/gen70900_zap.mbn': '7f97ba5a3dcec447a301f79596c115c14f11e53b0d946e83d6cca4c2d9a3d633',
}

REQUIRED_FILES = [
    'scripts/build-nt01-kernel.py',
    'scripts/build-nt01-bt.py',
    'scripts/prepare-unixnu-tree.py',
    'scripts/check-repro.py',
    'scripts/build-nt01-drivers-27.py',
    'scripts/sign-nt01-boot-avb.py',
    'scripts/test_nt01_audio_c.c',
    'tools/local_avb_pack.py',
    'tools/local_avb_repack.py',
    'tools/single_ram_boot.py',
    'tools/nt01-rot.m',
    'tools/trustcache_append_module.py',
    'tools/adt_add_identity.py',
    'tools/apply-profile.py',
    'tools/build-userland.sh',
    'tools/tiano/build.sh',
    'tools/tiano/bin/linux-x86_64/TianoCompress',
    'tools/tiano/bin/windows-x86_64/TianoCompress.exe',
    'tools/tiano/src/TianoCompress/TianoCompress.c',
    'userland/audio-hal/build.sh',
    'userland/audio-hal/Info.plist',
    'userland/audio-hal/src/NT01AudioHAL.c',
    'userland/audio-hal/src/AudioHALProbe.c',
    'userland/audio-hal/src/Nt01AudioAbi.h',
    'drivers/BaaCompat/BaaCompat.mm',
    'drivers/QcaBluetooth/qbt_tty_board.c',
    'drivers/QcaBluetooth/linux/btqca.c',
    'drivers/QcaBluetooth/linux/btqca.h',
    'drivers/ArmCpu/ArmCpu.cpp',
    'drivers/ArmDTPlatform/ArmDTPlatform.cpp',
    'drivers/DarwinBoot/DarwinBootPkg/Driver/DarwinBoot.c',
    'drivers/ShengUfs/NativeUfs.cpp',
    'drivers/NativeMetal/Cargo.toml',
    'kits/XnuPrelink/emit_prelink.py',
    'kits/Sm8550Platform/ShengGmu.c',
    'configs/profiles/desktop.toml',
    'configs/profiles/bluetooth.toml',
    'configs/profiles/audio.toml',
    'firmware/nt01/README.md',
    'docs/REPRODUCE.md',
    '.github/workflows/build-macos.yml',
]


def check_files():
    missing = [f for f in REQUIRED_FILES if not (REPO / f).is_file()]
    ok(not missing, "required files present" + (f" (missing: {missing[:5]})" if missing else ""))
    bad = []
    for rel, want in EXPECTED_SHA.items():
        p = REPO / rel
        if not p.is_file() or sha256(p) != want:
            bad.append(rel)
    ok(not bad, "pinned source/firmware sha256 match" + (f" (bad: {bad[:5]})" if bad else ""))


def check_patches():
    gfb = sorted((REPO / 'patches/gopframebuffer').glob('*.patch'))
    aks = sorted((REPO / 'patches/applekeystorestate').glob('*.patch'))
    ok(len(gfb) == 7, f"GopFramebuffer 7 upstream patches ({len(gfb)})")
    ok(len(aks) == 3, f"AppleKeyStoreState 3 upstream patches ({len(aks)})")
    for name, files in (('gopframebuffer', gfb), ('applekeystorestate', aks)):
        ok(all('diff --git' in p.read_text(encoding='utf-8', errors='replace') for p in files),
           f"{name} patches contain unified diffs")


def check_staging_and_telemetry():
    drv = (REPO / 'scripts/build-nt01-drivers-27.py').read_text(encoding='utf-8', errors='replace')
    ok('"fb-ignore-dst"' in drv and '"fb-full-only"' in drv, "staging script implements fb-ignore-dst / fb-full-only")
    probe = (REPO / 'package/Nt01DisplayProbe.cpp').read_text(encoding='utf-8', errors='replace')
    ok('struct Nt01SwapSnap' in probe and 'char buf[768]' in probe and ' SW=%u/%u/%u D=%ux%u' in probe,
       "Nt01DisplayProbe.cpp has SW= telemetry with 768-byte buffer")
    # Replay the staging text transform offline (no Xcode needed) to prove anchors match the vendored GopFramebuffer.
    try:
        stub = types.ModuleType('kernel_target')
        stub.ARCH = 'arm64e'
        stub.IOS_VERSION = '27.0'
        stub.TRIPLE = 'arm64e-apple-macos26.0'
        stub.check_object = lambda *a, **k: None
        sys.modules['kernel_target'] = stub
        os.environ.setdefault('UNIXNU_DEVICE', str(REPO))
        os.environ.setdefault('UNIXNU_PAGE_SIZE', '16384')
        spec = importlib.util.spec_from_file_location('nt01_build_drivers', REPO / 'scripts/build-nt01-drivers-27.py')
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        with tempfile.TemporaryDirectory() as td:
            dst = Path(td) / 'NativeLegacyDisplay.cpp'
            mod.stage_legacy_display_source(REPO / 'drivers/GopFramebuffer/NativeLegacyDisplay.cpp', dst)
            text = dst.read_text(encoding='utf-8', errors='replace')
        ok('PE_parse_boot_argn("fb-ignore-dst"' in text and 'PE_parse_boot_argn("fb-full-only"' in text
           and 'nt01FullOnly' in text and 'nt01IgnoreDst' in text,
           "stage_legacy_display_source anchors apply cleanly offline")
    except SystemExit as exc:
        ok(False, f"stage_legacy_display_source offline replay failed: {exc}")
    except Exception as exc:  # noqa: BLE001
        ok(False, f"stage_legacy_display_source offline replay exception: {exc}")


def check_board():
    board = load_toml(REPO / 'board.toml')
    if board is not None:
        args = board.get('payload', {}).get('kernel_args', [])
        ok(args == V9C_ARGS, f"board.toml kernel_args equals v9c baseline ({len(args)} tokens)")
        ok('window-auto=0' not in args and not any(t.startswith('window-auto=') for t in args),
           "board.toml does not disable window-auto")
        for tok in ('fb-rotate=0', 'dpu=2', 'dpu-scanout=2', 'fb-ignore-dst=1', 'fb-full-only=0'):
            ok(tok in args, f"board.toml contains {tok}")
        comps = board.get('components', {}).get('include', [])
        for c in ('GopFramebuffer', 'AppleKeyStoreState', 'ShengUfs', 'NativeMetal', 'XnuPrelink'):
            ok(c in comps, f"board.toml components includes {c}")
    else:
        text = (REPO / 'board.toml').read_text(encoding='utf-8')
        ok(all(t in text for t in ('fb-rotate=0', 'dpu=2', 'dpu-scanout=2', 'fb-ignore-dst=1', 'fb-full-only=0')),
           "board.toml has v9c tokens (text scan)")
    # profile filter sanity
    prof = {}
    for name in ('desktop', 'bluetooth', 'audio'):
        p = REPO / f'configs/profiles/{name}.toml'
        t = p.read_text(encoding='utf-8')
        m = re.search(r'remove_args\s*=\s*\[([^\]]*)\]', t)
        prof[name] = re.findall(r'"([^"]+)"', m.group(1)) if m else []
    ok(set(prof['desktop']) == {'bluetooth=1', 'audio=2'}, "desktop profile removes bluetooth=1 and audio=2")
    ok(prof['bluetooth'] == ['audio=2'], "bluetooth profile keeps bluetooth=1 and removes audio=2")
    ok(prof['audio'] == ['bluetooth=1'], "audio profile keeps audio=2 and removes bluetooth=1")


def check_pins_and_workflow():
    pins = (REPO / 'configs/companion-pins.toml').read_text(encoding='utf-8')
    ok('9c23b508716d5aef18e2cbc319fcb7c8c1e00444' in pins and 'GopFramebuffer' in pins,
       "companion-pins locks GopFramebuffer 9c23b508")
    ok('25b0619fcd700be9e3d0289c7a6b7404a6f69df5' in pins and 'AppleKeyStoreState' in pins,
       "companion-pins locks AppleKeyStoreState 25b0619f")
    ok('ccd2dc1b4e25d518e007812f39ce375164c8cebe' in pins, "companion-pins locks UniXNU core")
    wf = (REPO / '.github/workflows/build-macos.yml').read_text(encoding='utf-8')
    ok('mode' in wf and 'check' in wf and 'kernel' in wf, "GitHub Actions workflow exposes check/kernel modes")
    ok('macos-26' in wf, "workflow uses macos-26 runner for kernel")
    doc = (REPO / 'docs/REPRODUCE.md').read_text(encoding='utf-8')
    steps = re.findall(r'(?m)^###\s+(?:Step|步骤)\s+(\d+)', doc)
    ok(len(steps) >= 20 and '1' in steps and '20' in steps, f"REPRODUCE.md has >=20 steps ({len(steps)})")
    ok('fb-ignore-dst' in doc and 'single_ram_boot' in doc and 'nt01-rot' in doc,
       "REPRODUCE.md documents display flags, single_ram_boot and nt01-rot")


def check_public_hygiene():
    bad_patterns = [
        (re.escape('10.' + '36.109.') + r'\d+', 'private LAN IP'),
        (re.escape('/Users/' + 'chu' + 'zu'), 'author macOS path'),
        (re.escape('C:\\Users\\' + '101' + '70'), 'author Windows path'),
        (re.escape('101701445' + '6@qq.com'), 'author e-mail'),
    ]
    files = [REPO / 'docs/REPRODUCE.md', REPO / '.github/workflows/build-macos.yml']
    files += [p for p in (REPO / 'tools').rglob('*.py')]
    files += [p for p in (REPO / 'scripts').glob('*.py')]
    hits = []
    for f in files:
        if not f.is_file():
            continue
        text = f.read_text(encoding='utf-8', errors='replace')
        for pat, label in bad_patterns:
            if re.search(pat, text):
                hits.append(f'{f.relative_to(REPO)}: {label}')
    ok(not hits, "no internal IP / author username / local path / e-mail in new public files" + (f" ({hits[:4]})" if hits else ""))


def main() -> int:
    print(f"repository: {REPO}")
    check_files()
    check_patches()
    check_staging_and_telemetry()
    check_board()
    check_pins_and_workflow()
    check_public_hygiene()
    print(f"\n{len(PASSES)} checks passed, {len(FAILS)} failed")
    if FAILS:
        for f in FAILS:
            print(f"  FAILED: {f}")
        return 1
    print("CHECK_REPRO_OK")
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
