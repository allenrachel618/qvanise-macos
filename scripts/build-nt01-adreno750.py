#!/usr/bin/env python3
"""Build NT01 (SM8650 / Adreno 750v2, 0x43051401) GMU/SMMU/PM4/Adreno740 archive.

Generates board-specific headers under build/nt01-gmu/ from verified Linux v6.16/master
SM8650 registers and measured nt01.dtb OPP/bandwidth tables, stages patched A750
NativeAdrenoGpuContext.h (SQE 0x15000, preempt record 4208 KiB at 0x10600000), embeds
verified stock NT01 firmware from NT01_GPU_FW_DIR into __DATA_CONST,__const, and
archives build/adreno740/libAdreno740.a. No firmware binary ever enters Git.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path.cwd().resolve()
sys.path.insert(0, str(ROOT / 'scripts'))
from kernel_target import TRIPLE  # noqa: E402

DEVICE = Path(os.environ.get('UNIXNU_DEVICE') or Path(__file__).resolve().parents[1]).resolve()
PACKAGE = DEVICE / 'package'
OUT = ROOT / 'build/adreno740'
GMU_OUT = ROOT / 'build/nt01-gmu'
INC_OUT = ROOT / 'build/nt01-adreno750-inc'

# Pinned NT01 stock Adreno 750v2 (gen7_9_1) firmware extracted from vendor_a.erofs.
FIRMWARE_PINS = {
    'gmu_gen70900.bin': (78588, '9685f62c42543befcaee68d25355e16bf55cdb0d573bddcc9f6633f59eec3f72'),
    'gen70900_sqe.fw': (85364, 'f756bafe5f69a87161c7c53385386374a791861a574c244e845baba677993842'),
    'gen70900_zap.mbn': (12088, '7f97ba5a3dcec447a301f79596c115c14f11e53b0d946e83d6cca4c2d9a3d633'),
}

# Verified measured nt01.dtb qcom,gpu-pwrlevels-1 (ascending; index 0 is off sentinel).
# Bus indices map into NT01_GPU_BANDWIDTHS_KBPS from qcom,bus-table-ddr.
NT01_GPU_BANDWIDTHS_KBPS = [
    0, 2136718, 3000000, 6074218, 6671875,
    8171875, 10687500, 12449218, 14398437, 16500000,
]

NT01_GPU_OPPS = [
    (0, 0, 0),
    (231000000, 52, 1),
    (310000000, 56, 1),
    (366000000, 60, 3),
    (422000000, 64, 5),
    (500000000, 80, 5),
    (578000000, 128, 5),
    (629000000, 144, 6),
    (680000000, 192, 7),
    (720000000, 224, 7),
    (770000000, 256, 7),
    (834000000, 320, 8),
    (903000000, 384, 9),
]

NT01_GMU_OPPS = [
    (0, 0),
    (260000000, 0x40),
    (625000000, 0x80),
]

# Verified Linux master a6xx_gmu.xml + a6xx.xml offsets for SM8650 (ADRENO_7XX_GEN3).
GMU_REGS = {
    'REG_GMU_CM3_ITCM_START': 0x1b400,
    'REG_GMU_CM3_DTCM_START': 0x1c400,
    'REG_GMU_CM3_SYSRESET': 0x1f800,
    'REG_GMU_CM3_BOOT_CONFIG': 0x1f801,
    'REG_GMU_CM3_FW_INIT_RESULT': 0x1f81c,
    'REG_GMU_CM3_CFG': 0x1f82d,
    'REG_GMU_HFI_QTBL_ADDR': 0x1f985,
    'REG_GMU_HFI_QTBL_INFO': 0x1f984,
    'REG_GMU_HFI_CTRL_INIT': 0x1f986,
    'REG_GMU_HFI_CTRL_STATUS': 0x1f980,
    'REG_GMU_HOST2GMU_INTR_SET': 0x1f994,
    'REG_GMU_GMU2HOST_INTR_INFO': 0x1f992,
    'REG_GMU_GMU2HOST_INTR_CLR': 0x1f991,
    'REG_GMU_AO_HOST_INTERRUPT_STATUS': 0x23b05,
    'REG_GMU_AO_AHB_FENCE_CTRL': 0x23b10,
    'REG_GMU_AHB_FENCE_STATUS': 0x23b13,
    'REG_GMU_AHB_FENCE_RANGE_0': 0x23b11,
    'REG_GMU_SYS_BUS_CONFIG': 0x1f40f,
    'REG_GMU_ICACHE_CONFIG': 0x1f400,
    'REG_GMU_DCACHE_CONFIG': 0x1f401,
    'REG_GPU_GMU_CX_GMU_CX_FALNEXT_INTF': 0x1f8f1,
    'REG_GPU_GMU_CX_GMU_CX_FAL_INTF': 0x1f8f0,
    'REG_GMU_GENERAL_8': 0x1f9cd,
    'REG_GMU_GENERAL_9': 0x1f9ce,
    'REG_GMU_GENERAL_10': 0x1f9cf,
    'REG_GPU_RSCC_RSC_STATUS0_DRV0': 0x0004,
    'REG_RSCC_PDC_SLAVE_ID_DRV0': 0x000b,
    'REG_RSCC_HIDDEN_TCS_CMD0_ADDR': 0x000d,
    'REG_RSCC_HIDDEN_TCS_CMD0_DATA': 0x000e,
    'REG_RSCC_OVERRIDE_START_ADDR': 0x0100,
    'REG_RSCC_PDC_SEQ_START_ADDR': 0x0008,
    'REG_RSCC_PDC_MATCH_VALUE_LO': 0x0009,
    'REG_RSCC_PDC_MATCH_VALUE_HI': 0x000a,
    'REG_RSCC_SEQ_BUSY_DRV0': 0x0101,
    'REG_RSCC_SEQ_MEM_0_DRV0': 0x0180,
    'REG_CX_MISC_TCM_RET_CNTL': 0x0039,
    'REG_GBIF_QSB_SIDE0': 0x3c03,
    'REG_PDC_GPU_SEQ_START_ADDR': 0x1148,
    'REG_PDC_GPU_ENABLE_PDC': 0x1140,
}

# Verified 19-entry RPMh RSC/PDC init sequence for Adreno 750 (ADRENO_7XX_GEN3, non-a740_family).
RSC_PDC_SETUP = [
    (1, 0x0010, 0x01000000),
    (1, 0x002c, 0x00000001),
    (1, 0x0038, 0x00000000),
    (1, 0x0034, 0x00000000),
    (1, 0x0040, 0x00000000),
    (1, 0x003c, 0x00000000),
    (1, 0x0048, 0x80000000),
    (1, 0x0044, 0x00000000),
    (1, 0x0400, 0x00000000),
    (1, 0x0020, 0x00004520),
    (1, 0x0024, 0x00004510),
    (1, 0x0028, 0x00004514),
    (1, 0x0600, 0xeaaae5a0),
    (1, 0x0604, 0xe1a1ebab),
    (1, 0x0608, 0xa2e0a581),
    (1, 0x060c, 0xecac82e2),
    (1, 0x0610, 0x0020edad),
    (2, 0x4520, 0x00000000),
    (2, 0x4500, 0x80000001),
]

GMU_WINDOWS = [
    (0x03d6a000, 0x35000),  # ShengGmuCore (sm8650.dtsi gmu@3d6a000)
    (0x03d50000, 0x10000),  # ShengGmuRscc
    (0x0b280000, 0x10000),  # ShengGmuPdc
    (0x03d00000, 0x40000),  # ShengGmuGpu
    (0x03d9e000, 0x02000),  # ShengGmuCxMisc
]


def resolve_fw_dir() -> Path:
    candidates = []
    if os.environ.get('NT01_GPU_FW_DIR'):
        candidates.append(Path(os.environ['NT01_GPU_FW_DIR']))
    candidates += [
        ROOT / '.cache/firmware/nt01-gpu',
        DEVICE.parent / 'local_dumps/gpu_fw',
    ]
    for path in candidates:
        if all((path / name).is_file() for name in FIRMWARE_PINS):
            return path
    raise SystemExit(
        'Missing NT01 Adreno 750 firmware directory; set NT01_GPU_FW_DIR with '
        + ', '.join(sorted(FIRMWARE_PINS))
    )


def verify_firmware(fw_dir: Path) -> dict[str, Path]:
    paths: dict[str, Path] = {}
    for name, (exp_bytes, exp_sha) in FIRMWARE_PINS.items():
        path = fw_dir / name
        data = path.read_bytes()
        sha = hashlib.sha256(data).hexdigest()
        if len(data) != exp_bytes or sha != exp_sha:
            raise SystemExit(
                f'Firmware mismatch for {name}: got size={len(data)} sha256={sha}, '
                f'expected size={exp_bytes} sha256={exp_sha}'
            )
        paths[name] = path
    return paths


def generate_headers(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    gmu_bytes, gmu_sha = FIRMWARE_PINS['gmu_gen70900.bin']
    sha_c = ','.join(f'0x{gmu_sha[i:i + 2]}' for i in range(0, 64, 2))
    phys_c = ','.join(hex(base) for base, _ in GMU_WINDOWS)
    size_c = ','.join(hex(size) for _, size in GMU_WINDOWS)
    lines = [
        '/* Generated by build-nt01-adreno750.py from verified SM8650 XML/DTB. Do not commit. */',
        '#pragma once',
        '#include <stdint.h>',
        '#include <stddef.h>',
        *[f'#define {k} UINT32_C({v:#x})' for k, v in GMU_REGS.items()],
        '#define SHENG_GMU_CHIP_ID UINT32_C(0x43051401)',
        '#define SHENG_GMU_FW_CHIP_ID UINT32_C(0x07090100)',
        '#define SHENG_GMU_CORE_GPU_DELTA 0x6a000u',
        f'#define SHENG_GMU_FIRMWARE_BYTES {gmu_bytes}u',
        '#define SHENG_GMU_AO_FATAL_MASK 0x29u',
        '#define SHENG_GMU_CM3_FATAL_MASK 0x800000u',
        f'static const uint8_t sheng_gmu_firmware_sha256[32] = {{{sha_c}}};',
        f'static const uint64_t sheng_gmu_window_physical[5] = {{{phys_c}}};',
        f'static const size_t sheng_gmu_window_bytes[5] = {{{size_c}}};',
        'typedef struct { unsigned window; size_t byte_offset; uint32_t value; } ShengGmuSetupWrite;',
        f'#define SHENG_GMU_RSC_SETUP_COUNT {len(RSC_PDC_SETUP)}u',
        f'static const ShengGmuSetupWrite sheng_gmu_rsc_setup[{len(RSC_PDC_SETUP)}] = {{',
        *[f'    {{{w}, {off:#x}, {val:#x}u}},' for w, off, val in RSC_PDC_SETUP],
        '};',
        '',
    ]
    (out_dir / 'ShengGmuSource.h').write_text('\n'.join(lines), encoding='utf-8')

    gpu_rows = [
        f'    {{{hz}ULL, {lvl}u, {NT01_GPU_BANDWIDTHS_KBPS[bw_idx]}u, 0u, 0u}},'
        for hz, lvl, bw_idx in NT01_GPU_OPPS
    ]
    gmu_rows = [
        f'    {{{hz}ULL, {lvl}u, 0u, 0u, 0u}},'
        for hz, lvl in NT01_GMU_OPPS
    ]
    bw_c = ', '.join(f'{v}u' for v in NT01_GPU_BANDWIDTHS_KBPS)
    votes = [
        '/* Generated by build-nt01-adreno750.py from measured nt01.dtb. Do not commit. */',
        '#pragma once',
        '#include <stdint.h>',
        '#define SHENG_GMU_VOTES_CHIP_ID 0x43051401u',
        'typedef struct { uint64_t hz; uint32_t level, kbps, acd_present, acd; } ShengGmuOpp;',
        f'#define SHENG_GPU_OPPS {len(NT01_GPU_OPPS)}u',
        'static const ShengGmuOpp sheng_gpu_opps[] = {',
        *gpu_rows,
        '};',
        f'#define SHENG_GMU_OPPS {len(NT01_GMU_OPPS)}u',
        'static const ShengGmuOpp sheng_gmu_opps[] = {',
        *gmu_rows,
        '};',
        f'#define SHENG_GPU_BANDWIDTHS {len(NT01_GPU_BANDWIDTHS_KBPS)}u',
        f'static const uint32_t sheng_gpu_bandwidths[] = {{{bw_c}}};',
        'static const AdrenoHfiBcm sheng_bcm_policy[3] = {',
        '    {.buswidth = 16, .fixed = 0, .perfmode = 0, .perfmode_kbps = 0},',
        '    {.buswidth = 4, .fixed = 0, .perfmode = 0, .perfmode_kbps = 0},',
        '    {.buswidth = 0, .fixed = 1, .perfmode = 4, .perfmode_kbps = 10687500},',
        '};',
        '',
    ]
    (out_dir / 'ShengGmuVotesSource.h').write_text('\n'.join(votes), encoding='utf-8')

    cmd_db = [
        '/* Measured nt01.dtb /reserved-memory/aop_cmd_db_region@81c60000. Do not commit. */',
        '#pragma once',
        '#define SHENG_GMU_COMMAND_DB_BASE UINT64_C(0x81c60000)',
        '#define SHENG_GMU_COMMAND_DB_BYTES 0x20000u',
        '',
    ]
    (out_dir / 'ShengGmuCommandDbSource.h').write_text('\n'.join(cmd_db), encoding='utf-8')


def stage_gpu_context_header(adreno_dir: Path, inc_dir: Path) -> None:
    inc_dir.mkdir(parents=True, exist_ok=True)
    src = adreno_dir / 'NativeAdrenoGpuContext.h'
    text = src.read_text(encoding='utf-8')
    replacements = [
        ('GpuSqeBytes=0x13000,', 'GpuSqeBytes=0x15000,'),
        ('GpuPreemptRecordBytes=4192*1024,', 'GpuPreemptRecordBytes=4208*1024,'),
        ('GpuPreemptRecordIova=0x10000000, GpuPreemptRecord1Iova=0x10000000+0x418000,',
         'GpuPreemptRecordIova=0x10000000, GpuPreemptRecord1Iova=0x10600000,'),
    ]
    for old, new in replacements:
        if text.count(old) != 1:
            raise SystemExit(f'Unexpected NativeAdrenoGpuContext.h content at: {old}')
        text = text.replace(old, new)
    (inc_dir / 'NativeAdrenoGpuContext.h').write_text(text, encoding='utf-8')


def stage_gpu_context_source(adreno_dir: Path, inc_dir: Path) -> Path:
    """Stage NativeAdrenoGpuContext.cpp clamping SMMU stage-1 input width to 39 bits (nt01.dtb use-3-lvl-tables)."""
    inc_dir.mkdir(parents=True, exist_ok=True)
    src = adreno_dir / 'NativeAdrenoGpuContext.cpp'
    text = src.read_text(encoding='utf-8')
    old = 'input_bits_=NativeAdrenoSmmuInputBits(report->id2);'
    new = 'input_bits_=NativeAdrenoSmmuInputBits(report->id2);\n        if(input_bits_>39u)input_bits_=39u;'
    if text.count(old) != 1:
        raise SystemExit(f'Unexpected NativeAdrenoGpuContext.cpp content at: {old}')
    dst = inc_dir / 'NativeAdrenoGpuContext.cpp'
    dst.write_text(text.replace(old, new), encoding='utf-8')
    return dst


def main() -> int:
    fw_dir = resolve_fw_dir()
    fw_paths = verify_firmware(fw_dir)
    OUT.mkdir(parents=True, exist_ok=True)
    generate_headers(GMU_OUT)
    stage_gpu_context_header(ROOT / 'drivers/Adreno740', INC_OUT)
    staged_gpu_ctx_cpp = stage_gpu_context_source(ROOT / 'drivers/Adreno740', INC_OUT)

    c_recipe = json.loads(
        (ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/bsd_init.o.json')
        .read_text(encoding='utf-8').strip().rstrip(',')
    )
    cxx_recipe = json.loads(
        (ROOT / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json')
        .read_text(encoding='utf-8').strip().rstrip(',')
    )

    sources = [ROOT / 'kits/Sm8550Platform' / name for name in ('ShengGmu.c', 'ShengGmuCommandDb.c')]
    sources += [PACKAGE / 'Nt01GmuVotes.c']
    sources += [ROOT / 'kits/AdrenoFirmware' / name for name in
                ('AdrenoHfi.c', 'AdrenoHfiStartup.c', 'AdrenoHfiVotes.c', 'AdrenoFirmware.c')]
    sources += sorted(p for p in (ROOT / 'kits/ArmSmmu4K').glob('ArmSmmu4K*.c'))
    sources += [ROOT / 'kits/AdrenoPM4/AdrenoPM4.c']

    trace_hash = hashlib.sha256()
    for path in sorted((ROOT / 'drivers/Adreno740').glob('Native*')):
        if path.is_file():
            trace_hash.update(path.name.encode())
            trace_hash.update(path.read_bytes())
    trace_id = trace_hash.hexdigest()[:16]
    (OUT / 'gpu-trace-build.json').write_text(json.dumps({
        'source_sha256': trace_hash.hexdigest(),
        'trace_source_id': trace_id,
        'target': TRIPLE,
    }, indent=2) + '\n', encoding='utf-8')

    sources += [
        staged_gpu_ctx_cpp if p.name == 'NativeAdrenoGpuContext.cpp' else p
        for p in sorted(
            p for p in (ROOT / 'drivers/Adreno740').glob('NativeAdreno*.cpp')
            if p.name not in ('NativeAdrenoClient.cpp', 'NativeAdrenoService.cpp', 'NativeAdrenoAccelerator.cpp')
        )
    ]

    objects: list[Path] = []
    for source in sources:
        recipe = c_recipe if source.suffix == '.c' else cxx_recipe
        obj = OUT / (source.stem + ('.kit.o' if source.suffix == '.c' else '.o'))
        command: list[str] = []
        i = 0
        args = recipe['arguments']
        while i < len(args):
            value = args[i]
            if value == recipe['file']:
                command.append(str(source))
            elif value == '-o':
                command += ['-o', str(obj)]
                i += 1
            elif value in ('-MF', '-MJ'):
                i += 1
            elif value == '-Xclang' and args[i + 1].startswith('-W'):
                i += 1
            elif not value.startswith('-W') and value not in ('-MD', '-MP'):
                command.append(value)
            i += 1
        command += [
            '-I', str(INC_OUT),
            '-I', str(GMU_OUT),
            '-I', str(ROOT / 'kits/Sm8550Platform'),
            '-I', str(ROOT / 'kits/AdrenoFirmware'),
            '-I', str(ROOT / 'kits/AdrenoPM4'),
            '-I', str(ROOT / 'kits/ArmSmmu4K'),
            '-I', str(ROOT / '.cache/xnu-work/osfmk'),
            '-I', str(ROOT / 'drivers/Adreno740'),
            '-I', str(OUT / 'include'),
            '-DNATIVE_GPU_BUILD_ID=0x' + trace_id + 'ULL',
            '-Wall', '-Wextra', '-Werror',
            '-Wno-unused-parameter', '-Wno-incompatible-sysroot', '-Wno-c99-designator',
            '-Wno-reorder-init-list', '-Wno-deprecated-enum-enum-conversion',
            '-Wno-unknown-warning-option', '-Wno-unnecessary-virtual-specifier',
        ]
        result = subprocess.run(command, cwd=recipe['directory'], capture_output=True, text=True)
        if result.returncode:
            sys.exit(f'{source}:\n{result.stderr[-2500:]}')
        objects.append(obj)

    embedded = [
        ('_native_adreno_firmware_image', 'gmu_gen70900.bin'),
        ('_native_adreno_sqe_firmware_image', 'gen70900_sqe.fw'),
        ('_native_adreno_zap_image', 'gen70900_zap.mbn'),
    ]
    asm_lines = ['.section __DATA_CONST,__const']
    for label, key in embedded:
        fw_path = str(fw_paths[key])
        asm_lines += [
            '.p2align 12',
            f'.globl {label}',
            f'{label}:',
            f'.incbin {json.dumps(fw_path)}',
            f'{label}_end:',
            '.p2align 3',
            f'.globl {label}_size',
            f'{label}_size:',
            f'.quad {label}_end-{label}',
        ]
    (OUT / 'firmware.S').write_text('\n'.join(asm_lines) + '\n', encoding='utf-8')
    subprocess.run(['xcrun', 'clang', '-target', TRIPLE, '-Wno-incompatible-sysroot', '-c',
                    str(OUT / 'firmware.S'), '-o', str(OUT / 'firmware.o')], check=True)
    objects.append(OUT / 'firmware.o')

    archive = OUT / 'libAdreno740.a'
    subprocess.run(['xcrun', 'ar', 'rcs', str(archive), *[str(o) for o in objects]], check=True)
    defined = subprocess.run(['xcrun', 'nm', '-g', str(archive)], capture_output=True, text=True, check=True).stdout
    required = (
        '_ShengGmuColdStart',
        '_ShengGmuBuildStartup',
        '_ShengGmuCommandDbInputs',
        '_AdrenoFirmwarePlanGmu',
        '_ArmSmmu4KAttachStreams',
        '_ArmSmmu4KBindMmio',
        '_AdrenoPM4Type7',
        '_NativeAdrenoGmuContextBringup',
    )
    missing = [s for s in required if f' T {s}' not in defined and f' S {s}' not in defined]
    if missing:
        sys.exit('Required NT01 Adreno750 kit definitions absent: ' + ', '.join(missing))
    print(f'PASS: NT01 Adreno 750 archived {len(objects)} objects with all 8 required symbols')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
