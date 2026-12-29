#!/usr/bin/env python3
"""Build qvanise board interfaces using the actual 16 KiB kernel compilation record.

Derived from caihong's build_pad_kernel_support.py; all QVANISE paths and
messages are replaced with qvanise equivalents. `--check` performs an offline
input audit (no Xcode / xcrun required).
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
unixnu_scripts = Path(os.environ.get("UNIXNU_ROOT", str((root / "../../UniXNU").resolve()))) / "scripts"
if unixnu_scripts.is_dir() and str(unixnu_scripts) not in sys.path:
    sys.path.insert(0, str(unixnu_scripts))
record_path = root / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/bsd_init.o.json"
out = root / "build/qvanise-kernel"
source = root / "kits/qvanise/KernelSupport.c"


def find_rpmh_source():
    candidates = []
    for env in ("UNIXNU_SOURCES", "UNIXNU_DEVICE"):
        base = os.environ.get(env)
        if base:
            candidates.extend([
                Path(base) / "UniXNU-qvanise/package/QcomRpmh.c",
                Path(base) / "sources/UniXNU-qvanise/package/QcomRpmh.c",
            ])
    candidates.append(root / "sources/UniXNU-qvanise/package/QcomRpmh.c")
    for path in candidates:
        if path.is_file():
            return path
    return None


def check_inputs():
    rpmh = find_rpmh_source()
    return {
        "source": str(source),
        "source_exists": source.is_file(),
        "compilation_record": str(record_path),
        "compilation_record_exists": record_path.is_file(),
        "output_dir": str(out),
        "direct_ufs": os.environ.get("UNIXNU_PAD_DIRECT_UFS") == "1",
        "rpmh_source": str(rpmh) if rpmh else None,
        "runner_required": ["xcrun ar", "Xcode arm64e clang via bsd_init.o.json"],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="offline input audit only")
    args = parser.parse_args()
    if args.check:
        print(json.dumps(check_inputs(), indent=2))
        return 0
    if not source.is_file():
        raise SystemExit("missing qvanise kernel support source: " + str(source))
    if not record_path.is_file():
        raise SystemExit("missing kernel compilation record (run ./unixnu build kernel first): " + str(record_path))
    # The compile record is arm64e iOS 27; a direct invocation has no unixnu env.
    os.environ.setdefault("UNIXNU_XNU_ARCH", "arm64e")
    os.environ.setdefault("UNIXNU_IOS_VERSION", "27.0")
    from kernel_target import check_object
    out.mkdir(parents=True, exist_ok=True)
    record = json.loads(record_path.read_text().strip().rstrip(","))
    obj = out / "KernelSupport.o"
    argv, index = [], 0
    while index < len(record["arguments"]):
        value = record["arguments"][index]
        if value == record["file"]:
            argv.append(str(source))
        elif value == "-o":
            argv += ["-o", str(obj)]
            index += 1
        else:
            argv.append(value)
        index += 1
    if os.environ.get("UNIXNU_PAD_DPU_COMMIT_ACTIVE") == "1":
        argv.append("-DXNU_PAD_DPU_COMMIT_ACTIVE=1")
    if os.environ.get("UNIXNU_PAD_A750_GRAPHICS") == "1":
        argv.append("-DXNU_PAD_A750_GRAPHICS=1")
    subprocess.run(argv, cwd=record["directory"], check=True)
    check_object(obj.read_bytes(), "QVANISE kernel interfaces")
    objects = [obj]
    if os.environ.get("UNIXNU_PAD_DIRECT_UFS") == "1":
        reference = find_rpmh_source()
        if reference is None:
            raise SystemExit("QcomRpmh.c not found; set UNIXNU_SOURCES or UNIXNU_DEVICE to the private source tree")
        rpmh = out / "QcomRpmh.o"
        rpmh_argv = [str(reference) if argument == str(source) else str(rpmh) if argument == str(obj) else argument
                     for argument in argv]
        subprocess.run(rpmh_argv, cwd=record["directory"], check=True)
        check_object(rpmh.read_bytes(), "QVANISE RPMh command database parser")
        objects.append(rpmh)
    subprocess.run(["xcrun", "ar", "rcs", out / "libPadKernelSupport.a", *objects], check=True)
    print("built", out / "libPadKernelSupport.a")


if __name__ == "__main__":
    main()
