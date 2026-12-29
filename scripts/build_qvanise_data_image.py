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
    p.add_argument("--skip-setup", action="store_true",
                   help="mark Setup Assistant done (headless tablet; no keyboard to answer its panes)")
    p.add_argument("--auto-login", action="store_true",
                   help="log the seeded administrator in at boot (unattended seed, explicit opt-in)")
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

    # make-macos-data-seed.py takes the account as --user NAME:PASSWORD or as JSON on
    # stdin (--user-stdin); it has no --password-stdin. Never place the password in argv.
    cmd = [sys.executable, str(seed_tool), str(args.system_volume), str(args.output),
           "--gib", str(args.gib), "--volume-uuid", args.volume_uuid]
    if args.skip_setup:
        cmd.append("--skip-setup")
    account = None
    if args.user:
        if not args.password_stdin:
            raise SystemExit("--user needs --password-stdin: the seed tool reads the account as JSON on stdin")
        password = sys.stdin.readline().rstrip("\n")
        if not password:
            raise SystemExit("no password on stdin")
        account = json.dumps({"name": args.user, "password": password})
        cmd.append("--user-stdin")
        if args.auto_login:
            cmd.append("--auto-login")
    result = subprocess.run(cmd, check=True, capture_output=True, text=True, input=account)
    record = json.loads(result.stdout.strip().splitlines()[-1])

    image = Path(record["output"])
    if not image.is_file():
        raise SystemExit("Data image not produced: " + str(image))
    # The tool emits a packed seed (DBRDISK1): the file holds only the nonzero pages and
    # describes an N GiB APFS container, so the logical size, not st_size, is the check.
    sys.path.insert(0, str(args.unixnu_root / "drivers/DarwinBoot/Test"))
    import packed_ramdisk  # noqa: E402  (the seed format lives in the UniXNU checkout)
    packed, _header = packed_ramdisk.inspect(image)
    if packed["bytes"] != args.gib << 30:
        raise SystemExit(f"Data seed logical size {packed['bytes']} != {args.gib << 30}")
    out = {
        "image": str(image),
        "image_bytes": image.stat().st_size,
        "logical_bytes": packed["bytes"],
        "packed": packed["packed"],
        "seed_sha256": packed["sha256"],
        "encoded_sha256": packed["encoded_sha256"],
        "direct_ufs_partition": True,
        "volume_uuid": args.volume_uuid.upper(),
        "first_install": record.get("first_install", True),
        "skip_setup": bool(args.skip_setup),
        "account_created": bool(args.user),
        "auto_login": bool(args.user and args.auto_login),
        "generator": "UniXNU/scripts/make-macos-data-seed.py (macOS native hdiutil/ditto)",
    }
    meta = image.with_suffix(image.suffix + ".json")
    meta.write_text(json.dumps(out, indent=2) + "\n")
    print(json.dumps(out, indent=2))


if __name__ == "__main__":
    main()
