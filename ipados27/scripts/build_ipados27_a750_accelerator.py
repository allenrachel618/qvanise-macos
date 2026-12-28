#!/usr/bin/env python3
"""Stage the native Adreno accelerator class against the iPadOS 27 (24A446) IOAccelerator ABI."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys

DEVICE = Path(os.environ["UNIXNU_DEVICE"]).resolve()
PAD = DEVICE.parent
UPSTREAM = PAD / "sources/UniXNU"


def main():
    if len(sys.argv) != 2:
        raise SystemExit("Usage: build_ipados27_a750_accelerator.py <resolved kernel build tree>")
    tree = Path(sys.argv[1]).resolve(strict=True)
    sys.path.insert(0, str(tree / "scripts"))
    from kernel_target import ARCH, IOS_VERSION

    build = os.environ.get("UNIXNU_IPSW_BUILD", "24A446")
    if ARCH != "arm64e" or IOS_VERSION.split(".")[0] != "27" or build != "24A446":
        raise SystemExit(f"Expected arm64e iPadOS 27 (24A446), got {ARCH} {IOS_VERSION} {build}")

    plan_path = UPSTREAM / f"scripts/data/ioaccelerator-base-abi-{build}.json"
    plan = json.loads(plan_path.read_text())
    cache_path = DEVICE / f".cache/ipsw/{build}/kernelcache.decompressed"
    with cache_path.open("rb") as cache:
        digest = hashlib.file_digest(cache, "sha256").hexdigest()
    if digest != plan["kernelcache_sha256"]:
        raise SystemExit("Kernelcache digest mismatch for IOAccelerator ABI")

    output = tree / "build/adreno740-accelerator"
    output.mkdir(exist_ok=True)
    for name in ("Adreno740", "AdrenoMetal"):
        link = tree / "drivers" / name
        target = UPSTREAM / "drivers" / name
        if link.is_symlink() and link.resolve() == target.resolve():
            continue
        if link.exists() or link.is_symlink():
            if link.is_symlink():
                link.unlink()
            else:
                shutil.rmtree(link)
        link.symlink_to(target, target_is_directory=True)

    recipe = UPSTREAM / "scripts/build-adreno740-accelerator.py"
    source = recipe.read_text()
    original = "llvm = Path(run(['brew', '--prefix', 'llvm'], text=True).strip()) / 'bin'"
    assert source.count(original) == 1
    llvm = shutil.which("llvm-objcopy")
    assert llvm, "llvm-objcopy required"
    source = source.replace(original, "llvm = Path(linux_objcopy).parent")
    local_plan = tree / f"build/gpu-analysis/ioaccelerator-base-abi-{build}.json"
    local_plan.parent.mkdir(parents=True, exist_ok=True)
    local_plan.write_bytes(plan_path.read_bytes())
    namespace = {
        "__name__": "pad_a750_accelerator_recipe",
        "__file__": str(tree / "scripts/build-adreno740-accelerator.py"),
        "linux_objcopy": llvm,
    }
    exec(compile(source, str(recipe), "exec"), namespace)


if __name__ == "__main__":
    main()
