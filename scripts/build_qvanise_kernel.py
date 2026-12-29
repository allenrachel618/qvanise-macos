#!/usr/bin/env python3
"""macOS runner entry for the qvanise 16 KiB direct-UFS kernel build.

Run ONLY on a macOS runner with Xcode 26.6 and private Apple/vendor inputs.
`--dry-run` is safe offline and prints the exact command sequence.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[1]
UNIXNU = Path(os.environ.get("UNIXNU_ROOT", (ROOT / "../../UniXNU").resolve()))


def commands():
    return [
        [sys.executable, str(ROOT / "scripts/qvanise_build_preflight.py")],
        [sys.executable, str(ROOT / "scripts/prepare_qvanise_kernelcache.py")],
        [str(UNIXNU / "unixnu"), "defconfig", "qvanise_macos_defconfig"],
        [str(UNIXNU / "unixnu"), "build", "kernel"],
        [sys.executable, str(ROOT / "scripts/build_pad_kernel_support.py")],
        [str(UNIXNU / "unixnu"), "build", "kernel"],
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dry-run", action="store_true", help="print commands only; no build")
    opts = parser.parse_args()
    steps = commands()
    if opts.dry_run:
        print(json.dumps({
            "unixnu_root": str(UNIXNU),
            "unixnu_cli_exists": (UNIXNU / "unixnu").is_file(),
            "steps": [" ".join(str(x) for x in step) for step in steps],
            "after_build": [
                "Run prelink_pad_kernel.py to compute kernelcache_sha256 / early_security_init",
                "Fill board.toml [kernel.prelink] with the generated values",
            ],
        }, indent=2))
        return 0
    # These are payload/Data-stage inputs; they are NOT required for the kernel
    # link step (bsd_init.o.json is produced by the first ./unixnu build kernel).
    preflight = json.loads((ROOT / "evidence/qvanise-build-preflight.json").read_text())
    missing = preflight.get("missing_private_or_runner_inputs", [])
    if missing:
        print("NOTE: payload/Data-stage inputs not yet present (expected for kernel-only build):")
        for item in missing:
            print("  - " + item)
    if not (UNIXNU / "unixnu").is_file():
        raise SystemExit("UniXNU CLI not found at " + str(UNIXNU / "unixnu"))
    if not (ROOT / "local.toml").is_file():
        raise SystemExit("host-only local.toml with [upstream_bridge] is required for real builds")
    profile_path = UNIXNU / "profiles/os/macos-27.3-26C5035r/profile.toml"
    arch, ios_version, target = "arm64e", "27.0", "macosx"
    if profile_path.is_file():
        profile = tomllib.loads(profile_path.read_text()).get("os", {})
        arch = profile.get("arch", arch)
        ios_version = profile.get("ios_version", ios_version)
        target = profile.get("target", target)
    env = dict(os.environ, UNIXNU_PAD_DIRECT_UFS="1", UNIXNU_DEVICE=str(ROOT),
               UNIXNU_XNU_ARCH=arch, UNIXNU_IOS_VERSION=ios_version, UNIXNU_XNU_TARGET=target)
    tree = UNIXNU / "out" / "qvanise" / "macos-27.3-26C5035r" / "qvanise_macos" / "tree"
    # The compile records are produced inside the assembled tree by the first
    # kernel pass; run the support builder from the tree copy so root is the tree.
    steps = [[sys.executable, str(tree / "scripts/build_pad_kernel_support.py")]
             if list(step) == [sys.executable, str(ROOT / "scripts/build_pad_kernel_support.py")] else step
             for step in steps]
    obj_dir = tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837"
    framework = tree / ".cache/fakeroot/System/Library/Frameworks/Kernel.framework/Versions/A"
    bootstrap_pass_used = False
    for idx, step in enumerate(steps):
        # First ./unixnu build kernel is the bootstrap pass: UniXNU intentionally
        # skips archive checks and stops at the link with undefined symbols, only
        # producing compile records and kernel headers for the archive builders.
        is_kernel_build = str(step[0]) == str(UNIXNU / "unixnu") and list(step[1:]) == ["build", "kernel"]
        bootstrap = is_kernel_build and not bootstrap_pass_used
        r = subprocess.run([str(x) for x in step], cwd=ROOT, env=env)
        if r.returncode != 0:
            records_ready = ((obj_dir / "osfmk/DEVELOPMENT/startup.o.json").is_file()
                             and (obj_dir / "link.filelist").is_file()
                             and any((framework / d / "kern/clock.h").is_file()
                                     for d in ("Headers", "PrivateHeaders")))
            if bootstrap and records_ready:
                bootstrap_pass_used = True
                print("bootstrap pass stopped at expected undefined symbols; compile records ready")
            else:
                raise SystemExit(f"build step failed ({r.returncode}): {' '.join(str(x) for x in step)}")
        elif bootstrap:
            bootstrap_pass_used = True
    print("qvanise 16 KiB direct-UFS kernel linked; compute prelink hashes next.")


if __name__ == "__main__":
    raise SystemExit(main())
