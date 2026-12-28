#!/usr/bin/env python3
"""Build QVANISE KernelSupport27 + BootWatchdogPolicy27 + QcomRpmh for iPadOS 27."""
import json
import os
from pathlib import Path
import subprocess

from kernel_target import check_object

root = Path(__file__).resolve().parents[1]
device = Path(os.environ["UNIXNU_DEVICE"]).resolve()
pad = device.parent
record = json.loads((root / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/bsd_init.o.json").read_text().strip().rstrip(","))
out = root / "build/qvanise-kernel"
out.mkdir(parents=True, exist_ok=True)


def compile_c(src: Path, obj: Path, extra_flags=()):
    arguments, index = [], 0
    while index < len(record["arguments"]):
        value = record["arguments"][index]
        if value == record["file"]:
            arguments.append(str(src))
        elif value == "-o":
            arguments += ["-o", str(obj)]
            index += 1
        else:
            arguments.append(value)
        index += 1
    arguments.extend(extra_flags)
    subprocess.run(arguments, cwd=record["directory"], check=True)
    check_object(obj.read_bytes(), src.name)


extra = [f"-I{pad / 'package'}", "-DXNU_PAD_DPU_COMMIT_ACTIVE=1", "-DXNU_PAD_A750_GRAPHICS=1"]
ks_obj = out / "KernelSupport27.o"
compile_c(device / "package/KernelSupport27.c", ks_obj, extra)

wdt_obj = out / "BootWatchdogPolicy27.o"
compile_c(device / "package/BootWatchdogPolicy27.c", wdt_obj, extra)

rpmh_obj = out / "QcomRpmh.o"
compile_c(pad / "sources/UniXNU-qvanise/package/QcomRpmh.c", rpmh_obj, extra)

archive = out / "libPadKernelSupport.a"
archive.unlink(missing_ok=True)
subprocess.run(["xcrun", "ar", "rcs", archive, ks_obj, wdt_obj, rpmh_obj], check=True)
