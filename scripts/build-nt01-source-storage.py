#!/usr/bin/env python3
"""Build libNt01SourceStorage.a (SM8650 UFS 4.0 + root-partition=unixnu + RamBlock).

Stages the pinned UniXNU/ShengUfs source into a temporary directory, applies the
NT01 dual-boot SM8650 patch, authenticates scripts/policies/macos-27.3-26C5035r/,
compiles against the live XNU compile records with -DNT01_UFS_NO_BOOT_OBSERVER=1
and zero weak symbols, and emits build/nt01-source-storage/libNt01SourceStorage.a
plus root-policies.bin.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path.cwd().resolve()
DEVICE = Path(os.environ.get('UNIXNU_DEVICE') or Path(__file__).resolve().parents[1]).resolve()
PACKAGE = DEVICE / 'package'
UFS_PATCHES = (
    DEVICE / 'patches/ufs/0001-nt01-sm8650-ufs4-dualboot.patch',
)


def helper(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise SystemExit(f'cannot load helper module: {path}')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stage_ufs_source(upstream: Path, stage: Path) -> None:
    if stage.exists():
        shutil.rmtree(stage)
    shutil.copytree(
        upstream,
        stage,
        ignore=shutil.ignore_patterns('.git'),
    )
    local_vars = subprocess.check_output(['git', 'rev-parse', '--local-env-vars'], text=True).split()
    env = {k: v for k, v in os.environ.items() if k not in local_vars}
    env['GIT_NO_REPLACE_OBJECTS'] = '1'
    env['GIT_CEILING_DIRECTORIES'] = str(stage.parent)
    git = ['git', '-c', 'core.autocrlf=false', '-c', 'core.eol=lf']
    for patch in UFS_PATCHES:
        p = str(patch.resolve())
        subprocess.run([*git, 'apply', '--check', p], cwd=stage, env=env, check=True)
        subprocess.run([*git, 'apply', p], cwd=stage, env=env, check=True)


def locate_policies(tree: Path, build_id: str, explicit: Path | None) -> Path:
    if explicit is not None:
        return explicit.resolve()
    cand = tree / f'build/verified-root-{build_id}'
    if cand.is_dir():
        return cand.resolve()
    os_profile_env = os.environ.get('UNIXNU_OS_PROFILE')
    os_profile = Path(os_profile_env).parent.name if os_profile_env else 'macos-27.3-26C5035r'
    for base in (DEVICE, tree):
        p = base / 'scripts/policies' / os_profile
        if (p / 'OS/trusted-key.bin').is_file():
            return p.resolve()
    raise SystemExit(f'No signed policy directory found for {build_id} ({os_profile})')


def build_policy_bundle(policies: Path, out: Path, build_id: str) -> bytes:
    tables_in_userdata = os.environ.get('XNU_SOURCE_STORAGE_TABLES', 'userdata') == 'userdata'
    default_policies = 'OS,SystemOS,App' if (policies / 'App').is_dir() else 'OS,SystemOS'
    selected = [
        name.strip()
        for name in (os.environ.get('UNIXNU_SOURCE_STORAGE_POLICIES')
                     or os.environ.get('XNU_SOURCE_STORAGE_POLICIES', default_policies)).split(',')
        if name.strip() in ('OS', 'SystemOS', 'App')
    ]
    if not selected:
        raise SystemExit('UNIXNU_SOURCE_STORAGE_POLICIES names no policy')
    key = (policies / selected[0] / 'trusted-key.bin').read_bytes()
    if len(key) != 395 or any(key != (policies / name / 'trusted-key.bin').read_bytes() for name in selected):
        raise SystemExit('All selected root policies must share the same 395-byte owner key')

    manifests: list[bytes] = []
    for name, prefix in (('OS', 'UNIXNU_ROOT_OS'), ('SystemOS', 'UNIXNU_ROOT_SYSTEMOS'), ('App', 'UNIXNU_ROOT_APP')):
        if name not in selected:
            continue
        digest = os.environ.get(prefix + '_SHA256')
        identity = os.environ.get(prefix + '_UUID')
        if not (digest and identity):
            raise SystemExit(f'OS profile missing [root] {name.lower()}_image_sha256 / uuid')
        vpath = policies / name / 'verification.json'
        verification = json.loads(vpath.read_text(encoding='utf-8'))
        if (not verification['real_c_signature_and_block_verification']
                or verification['image_sha256'] != digest
                or verification['volume_uuid'] != identity.upper()
                or verification['trusted_key_sha256'] != hashlib.sha256(key).hexdigest()):
            raise SystemExit(f'{name}: verification.json does not match {build_id} profile')
        header = policies / name / 'manifest.header.bin'
        full = policies / name / 'manifest.bin'
        if tables_in_userdata and header.is_file():
            data = header.read_bytes()
            if len(data) != 544 or data[56:88].hex() != digest:
                raise SystemExit(f'{header}: invalid policy header')
            manifests.append(data)
        elif full.is_file():
            data = full.read_bytes()
            if len(data) < 544 or data[56:88].hex() != digest:
                raise SystemExit(f'{full}: invalid policy manifest')
            manifests.append(data[:544] if tables_in_userdata else data)
        else:
            raise SystemExit(f'{name}: neither manifest.header.bin nor manifest.bin found in {policies / name}')

    cursor = 32 + 16 * len(manifests)
    table = bytearray()
    for data in manifests:
        table += struct.pack('<QQ', cursor, len(data))
        cursor += len(data)
    bundle = struct.pack('<8sQQQ', b'VROOTB01', 1, len(manifests), cursor) + bytes(table) + b''.join(manifests)
    (out / 'root-policies.bin').write_bytes(bundle)
    return key


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tree', type=Path, default=ROOT)
    parser.add_argument('--policy-dir', type=Path, default=None)
    parser.add_argument('--check-inputs', action='store_true')
    args = parser.parse_args()

    tree = args.tree.resolve()
    build_id = os.environ.get('UNIXNU_IPSW_BUILD') or '26C5035r'
    if os.environ.get('UNIXNU_XNU_ARCH', 'arm64e') != 'arm64e':
        parser.error('NT01 source storage requires arm64e')
    if int((os.environ.get('UNIXNU_IOS_VERSION') or '27').split('.')[0]) < 27:
        parser.error('NT01 source storage requires macOS/iOS 27+')

    out = tree / 'build/nt01-source-storage'
    out.mkdir(parents=True, exist_ok=True)
    policies = locate_policies(tree, build_id, args.policy_dir)
    key = build_policy_bundle(policies, out, build_id)

    storage = (tree / 'refer/IOStorageFamily').resolve()
    ufs_upstream = (tree / 'drivers/ShengUfs').resolve()
    ram_source = (tree / 'drivers/RamBlock/NativeRamBlock.cpp').resolve()
    verified_root_dir = (tree / 'kits/VerifiedRoot').resolve()
    virtio_block_dir = (tree / 'drivers/VirtioMmioBlock').resolve()

    if args.check_inputs:
        for req in (storage, ufs_upstream / 'NativeUfs.cpp', ram_source,
                    verified_root_dir / 'src/verified_root.c',
                    verified_root_dir / 'adapters/xnu_crypto.c',
                    *UFS_PATCHES):
            if not req.exists():
                raise SystemExit(f'Missing input: {req}')
        print(f'NT01 source storage inputs validated ({policies})')
        return 0

    sys.path.insert(0, str(tree / 'scripts'))
    build_mod = helper('source_compile', tree / 'scripts/build-sheng-source-drivers.py')
    headers_mod = helper('source_headers', tree / 'scripts/prepare-storage-headers.py')
    target_mod = helper('source_target', tree / 'scripts/kernel_target.py')
    from unixnu.util import tool  # type: ignore

    header_report = headers_mod.prepare(storage, '7edb88fbae296fb7c8ce2f64e115e116e566d51c', out / 'headers')

    anchor = out / 'RootAnchor.c'
    anchor.write_text(
        '#include <stdint.h>\nconst uint8_t verified_root_key[395] = {'
        + ','.join(str(b) for b in key) + '};\n',
        encoding='utf-8',
    )

    base = out / 'IOBlockStorageDevice.cpp'
    original = (storage / 'IOBlockStorageDevice.cpp').read_text(encoding='utf-8')
    macro = 'OSDefineMetaClassAndAbstractStructors(IOBlockStorageDevice,IOService)'
    if original.count(macro) != 1:
        raise SystemExit('Pinned IOBlockStorageDevice registration macro changed')
    base.write_text(
        original.replace(
            macro,
            '''
extern "C" const OSMetaClass *native_source_storage_parent(void);
OSDefineMetaClassWithInit(IOBlockStorageDevice, IOService, )
IOBlockStorageDevice::MetaClass::MetaClass()
    : OSMetaClass("UniXNUBlockStorageDevice", native_source_storage_parent(), sizeof(IOBlockStorageDevice)) {}
OSDefineAbstractStructors(IOBlockStorageDevice, IOService)
OSDefineOperatorMethods(IOBlockStorageDevice)
''',
        ),
        encoding='utf-8',
    )

    obj_dir = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    cpp_rec = json.loads((obj_dir / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json').read_text().strip().rstrip(','))
    c_rec = json.loads((obj_dir / 'osfmk/DEVELOPMENT/startup.o.json').read_text().strip().rstrip(','))
    bsd_rec = json.loads((obj_dir / 'bsd/DEVELOPMENT/kern_exec.o.json').read_text().strip().rstrip(','))

    includes = [
        '-I', str(out / 'headers/include'),
        '-I', str(verified_root_dir / 'include'),
        '-I', str(virtio_block_dir),
        '-I', str(tree / '.cache/xnu-work/osfmk'),
        '-I', str(PACKAGE),
    ]
    flags = [
        '-DNATIVE_UFS_SOURCE_API=1',
        '-DNATIVE_VERIFIED_BLOCK=1',
        '-DNATIVE_VERIFIED_BLOCK_MULTI_POLICY=1',
        '-DNATIVE_VERIFIED_POLICY_HANDOFF=1',
        '-DNT01_UFS_NO_BOOT_OBSERVER=1',
        '-DNT01_UFS_DEFAULT_ROOT_PARTITION="unixnu"',
    ]
    if os.environ.get('UNIXNU_XNU_TARGET') == 'macosx':
        osx = out / 'macos-target.h'
        osx.write_text(
            '/* Generated: macOS IOStorageFamily ABI on the iOS-triple kernel. */\n'
            '#include <TargetConditionals.h>\n#undef TARGET_OS_OSX\n#define TARGET_OS_OSX 1\n',
            encoding='utf-8',
        )
        flags += ['-include', str(osx)]

    objcopy = tool('llvm-objcopy')
    objects: list[Path] = []
    inputs: dict[str, str] = {}

    with tempfile.TemporaryDirectory(prefix='nt01-ufs-stage-') as tmp:
        stage = Path(tmp) / 'ShengUfs'
        stage_ufs_source(ufs_upstream, stage)
        ufs_source = stage / 'NativeUfs.cpp'
        sources = [
            base,
            ufs_source,
            ram_source,
            PACKAGE / 'SourceStorage.cpp',
            PACKAGE / 'SourceRootPolicies.cpp',
            PACKAGE / 'SourceRootBinding.cpp',
            verified_root_dir / 'src/verified_root.c',
            verified_root_dir / 'adapters/xnu_crypto.c',
            # VFS firmware reads use the BSD/kern_exec compile record, not the
            # generic startup.o record (the latter collides with OSFmk types).
            PACKAGE / 'WifiFirmware.c',
            anchor,
        ]
        for source in sources:
            record = bsd_rec if source.name == 'WifiFirmware.c' else (c_rec if source.suffix == '.c' else cpp_rec)
            output = out / (source.stem + '.o')
            command = build_mod.compile_command(record, source, output, includes, flags)
            if source == base:
                command.append('-Wno-error')
            result = subprocess.run(
                command, cwd=record['directory'], text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            )
            (out / (source.stem + '.command.json')).write_text(json.dumps(command, indent=2) + '\n', encoding='utf-8')
            (out / (source.stem + '.log')).write_text(result.stdout, encoding='utf-8')
            if result.returncode:
                raise SystemExit(f'{source.name} failed:\n{result.stdout[-6000:]}')
            target_mod.check_object(output.read_bytes(), source.name)
            if source.name in ('IOBlockStorageDevice.cpp', 'NativeUfs.cpp', 'NativeRamBlock.cpp'):
                late = output.with_suffix('.late.o')
                subprocess.run(
                    [objcopy, '--remove-section=__DATA,__mod_init_func',
                     f'--globalize-symbol=__GLOBAL__sub_I_{source.name}', str(output), str(late)],
                    check=True,
                )
                output = late
            objects.append(output)
            inputs[str(source.name)] = sha(source)

    archive = out / 'libNt01SourceStorage.a'
    archive.unlink(missing_ok=True)
    subprocess.run(['xcrun', 'ar', 'rcs', str(archive), *[str(o) for o in objects]], check=True)

    # Mirror archive to the catalog output path so any framework check finds it.
    catalog_output = tree / 'build/sheng-ufs/libShengUfs.a'
    catalog_output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(archive, catalog_output)

    report = {
        'archive': str(archive),
        'archive_sha256': sha(archive),
        'sources': inputs,
        'patches': {p.name: sha(p) for p in UFS_PATCHES},
        'headers': header_report,
        'target': target_mod.TRIPLE,
        'policy_bundle_sha256': sha(out / 'root-policies.bin'),
        'trusted_key_sha256': hashlib.sha256(key).hexdigest(),
        'default_root_partition': 'unixnu',
        'runtime_qualified': False,
    }
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(f'NT01 source storage built: {archive} ({len(objects)} objects, root-partition=unixnu)')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
