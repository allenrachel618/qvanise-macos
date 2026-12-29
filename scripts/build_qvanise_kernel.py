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

ROOT = Path(__file__).resolve().parents[1]
UNIXNU = Path(os.environ.get("UNIXNU_ROOT", (ROOT / "../../UniXNU").resolve()))


def commands():
    return [
        [sys.executable, str(ROOT / "scripts/qvanise_build_preflight.py")],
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
    env = dict(os.environ, UNIXNU_PAD_DIRECT_UFS="1", UNIXNU_DEVICE=str(ROOT))
    for step in steps:
        subprocess.run([str(x) for x in step], cwd=ROOT, env=env, check=True)
    print("qvanise 16 KiB direct-UFS kernel linked; compute prelink hashes next.")


if __name__ == "__main__":
    raise SystemExit(main())
