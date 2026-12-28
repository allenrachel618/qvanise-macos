#!/usr/bin/env python3
"""Linux-compatible wrapper around UniXNU's build-fileset-release-reference.py."""
import os
from pathlib import Path
import sys

tree = Path(__file__).resolve().parents[1]
orig = tree / "scripts/build-fileset-release-reference.py"
source = orig.read_text()

old_flags = "flags = '-Wno-reserved-identifier -Wno-pre-c11-compat -Wno-missing-designated-field-initializers -Wno-suggest-override -Wno-unnecessary-virtual-specifier -Wno-suggest-destructor-override -Wno-ms-bitfield-padding -DXNU_NATIVE_PAN=1 -DXNU_SOURCE_CORECRYPTO14=1 -DXNU_BOOT_PROGRESS=0'"
new_flags = "flags = '-DXNU_BOARD_QVANISE=1 -fptrauth-function-pointer-type-discrimination -Xclang -fptrauth-block-descriptor-pointers -Wno-reserved-identifier -Wno-pre-c11-compat -Wno-missing-designated-field-initializers -Wno-suggest-override -Wno-unnecessary-virtual-specifier -Wno-suggest-destructor-override -Wno-ms-bitfield-padding -DXNU_NATIVE_PAN=1 -DXNU_SOURCE_CORECRYPTO14=1 -DXNU_BOOT_PROGRESS=0'"
assert source.count(old_flags) == 1
source = source.replace(old_flags, new_flags, 1)

# Inject Linux host make arguments & env vars matching build-xnu-4k-baseline.sh
old_env = """    env = dict(os.environ, KERNEL_SDKROOT=str(sdk),
               XNU_AVAILABILITY_PL=str(sdk/'usr/local/libexec/availability.pl'))"""
new_env = """    env = dict(os.environ, KERNEL_SDKROOT=str(sdk),
               XNU_AVAILABILITY_PL=str(sdk/'usr/local/libexec/availability.pl'))
    clt = os.environ.get('CLT_PREFIX') or os.environ.get('UNIXNU_TOOLCHAIN', '')
    if os.uname().sysname == 'Linux':
        env['PLATFORM'] = 'iPhoneOS'
        if clt:
            env['HOST_CC'] = f'{clt}/bin/xnu-host-cc'
            env['MIGCOM'] = f'{clt}/libexec/migcom'"""
assert source.count(old_env) == 1
source = source.replace(old_env, new_env, 1)

old_sdk = "'SDKROOT=iphoneos',"
new_sdk = "f\"SDKROOT={os.environ.get('XNU_SDKROOT', 'iphoneos')}\","
assert source.count(old_sdk) == 1
source = source.replace(old_sdk, new_sdk, 1)

old_jobs = "'MAKEJOBS=-j8',"
new_jobs = "f'MAKEJOBS=-j{os.cpu_count() or 8}',"
assert source.count(old_jobs) == 1
source = source.replace(old_jobs, new_jobs, 1)

old_tail = "f'OBJROOT={output}/{mode}-obj',f'SYMROOT={output}/{mode}-sym',f'DSTROOT={output}/{mode}-dst']"
new_tail = (
    "f'OBJROOT={output}/{mode}-obj',f'SYMROOT={output}/{mode}-sym',f'DSTROOT={output}/{mode}-dst',\n"
    "        *(['TIGHTBEAMC=tightbeamc-not-supported', 'BUILD_DSYM=0',\n"
    "           f'MEMORY_SIZE={os.sysconf(\"SC_PHYS_PAGES\") * os.sysconf(\"SC_PAGE_SIZE\")}',\n"
    "           f'SYSCTL_HW_PHYSICALCPU={os.cpu_count() or 8}',\n"
    "           f'SYSCTL_HW_LOGICALCPU={os.cpu_count() or 8}',\n"
    "           f'LD_KERNEL_LIBS={sdk}/usr/local/lib/kernel/libcc_kext.a']\n"
    "          if os.uname().sysname == 'Linux' else [])]"
)
assert source.count(old_tail) == 1
source = source.replace(old_tail, new_tail, 1)

# Also stub _qvanise_*, _qvanise_*, _PE_builtin_boot_args for BOTH macOS ld64 and Linux ld64.lld error formats
old_stub = r"""stub_names = sorted(set(re.findall(r'^\s+"(_(?:native_[a-z0-9_]+|boot_log_[a-z0-9_]+|boot_cache_input_capture))"', build_log, re.M)))"""
new_stub = r"""stub_names = sorted(set(re.findall(r'(?:^\s+"|undefined symbol:\s+)(_(?:native_[a-z0-9_]+|boot_log_[a-z0-9_]+|boot_cache_input_capture|qvanise_[a-z0-9_]+|qvanise_[a-z0-9_]+|PE_builtin_boot_args|arm64_platform_[a-z0-9_]+))(?:"|$)', build_log, re.M)))"""
assert source.count(old_stub) == 1
source = source.replace(old_stub, new_stub, 1)

ns = {"__file__": str(orig), "__name__": "__main__"}
exec(compile(source, str(orig), "exec"), ns)
