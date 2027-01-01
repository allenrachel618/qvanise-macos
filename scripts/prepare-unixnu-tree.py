#!/usr/bin/env python3
"""Overlay the device repository's pinned driver snapshots onto a clean UniXNU checkout.

The UniXNU core commit pins older submodule revisions.  NT01 is qualified
against the snapshots vendored under drivers/ and kits/ in this repository
(GopFramebuffer 9c23b508, AppleKeyStoreState 25b0619f, ArmCpu/ArmDTPlatform/
DarwinBoot/ShengUfs/NativeMetal/XnuPrelink/Sm8550Platform).  Running this
after checking out UniXNU makes the working tree match the release build.
"""
from __future__ import annotations

import argparse
import shutil
from pathlib import Path

DRIVER_OVERLAYS = [
    "GopFramebuffer",
    "AppleKeyStoreState",
    "ArmCpu",
    "ArmDTPlatform",
    "DarwinBoot",
    "ShengUfs",
    "NativeMetal",
]
KIT_OVERLAYS = [
    "XnuPrelink",
    "Sm8550Platform",
]


def overlay(src: Path, dst: Path) -> None:
    if not src.is_dir():
        raise SystemExit(f"missing vendored directory: {src}")
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(src, dst, ignore=shutil.ignore_patterns(".git", "__pycache__", "*.pyc", "*.o"))
    n = sum(1 for p in dst.rglob("*") if p.is_file())
    print(f"overlay {src} -> {dst} ({n} files)")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--unixnu", required=True, help="UniXNU core checkout")
    ap.add_argument("--device", default=str(Path(__file__).resolve().parents[1]))
    a = ap.parse_args()
    u = Path(a.unixnu).resolve()
    d = Path(a.device).resolve()
    if not (u / "scripts/unixnu/kernel.py").is_file():
        raise SystemExit(f"{u} does not look like a UniXNU checkout")
    for name in DRIVER_OVERLAYS:
        overlay(d / "drivers" / name, u / "drivers" / name)
    for name in KIT_OVERLAYS:
        overlay(d / "kits" / name, u / "kits" / name)
    print("UNIXNU_TREE_READY")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
