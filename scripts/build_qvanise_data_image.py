#!/usr/bin/env python3
"""macOS-runner wrapper: generate the 82 GiB raw APFS Data partition image.

Uses UniXNU's macOS-native make-macos-data-seed.py (hdiutil/ditto; no Linux
apfsprogs needed) and emits out/ufs-100g/unixnu-data.apfs.json with the
fields required by direct-UFS payload/kernel checks. Never fabricates values.
"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
UUID_RE = re.compile(r"^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--unixnu-root", type=Path, required=True)
    p.add_argument("--system-volume", type=Path, required=True,
                   help="mounted macOS 27.3 26C62 system volume or its DMG image from the IPSW")
    p.add_argument("--output", type=Path, default=ROOT / "out/ufs-100g/unixnu-data.apfs")
    p.add_argument("--volume-uuid", required=True, help="must match CONFIG_XNU_OWNER_DATA_VOLUME_UUID")
    p.add_argument("--user", required=True)
    p.add_argument("--password-stdin", action="store_true")
    p.add_argument("--gib", type=int, default=82)
    args = p.parse_args()

    if os.geteuid() != 0:
        raise SystemExit("run as root: the Data template preserves owners")
    if not UUID_RE.fullmatch(args.volume_uuid):
        raise SystemExit("--volume-uuid must be a canonical UUID")
    if not args.system_volume.exists():
        raise SystemExit("system volume not found: " + str(args.system_volume))
    seed_tool = args.unixnu_root / "scripts/make-macos-data-seed.py"
    if not seed_tool.is_file():
        raise SystemExit("missing " + str(seed_tool))

    cmd = [sys.executable, str(seed_tool), str(args.system_volume), str(args.output),
           "--gib", str(args.gib), "--volume-uuid", args.volume_uuid, "--user", args.user]
    if args.password_stdin:
        cmd.append("--password-stdin")
    result = subprocess.run(cmd, check=True, capture_output=True, text=True)
    record = json.loads(result.stdout.strip().splitlines()[-1])

    image = Path(record["output"])
    if not image.is_file():
        raise SystemExit("Data image not produced: " + str(image))
    size = image.stat().st_size
    if size != args.gib << 30:
        raise SystemExit(f"Data image size {size} != {args.gib << 30}")
    out = {
        "image": str(image),
        "image_bytes": size,
        "direct_ufs_partition": True,
        "volume_uuid": args.volume_uuid.upper(),
        "first_install": record.get("first_install", True),
        "generator": "UniXNU/scripts/make-macos-data-seed.py (macOS native hdiutil/ditto)",
    }
    meta = image.with_suffix(image.suffix + ".json")
    meta.write_text(json.dumps(out, indent=2) + "\n")
    print(json.dumps(out, indent=2))


if __name__ == "__main__":
    main()
