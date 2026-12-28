#!/usr/bin/env python3
"""Offline input-gap closure checker (redacted; never prints private values)."""
import hashlib
import json
import re
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORK = Path("/home/rog/projects/macos-qvanise/qvanise-macos")
PRIV = Path("/home/rog/projects/macos-qvanise/private")
PACK = PRIV / "qvanise-evidence-offline.tar.gz"
CHIP = PRIV / "unique-chip-id.txt"


def main():
    chip = CHIP.read_text().strip() if CHIP.is_file() else ""
    chip_ok = bool(re.fullmatch(r"[0-9a-f]{8}", chip))
    chip_hash = hashlib.sha256(chip.encode()).hexdigest()[:12] if chip_ok else None
    board = tomllib.loads((WORK / "board.toml").read_text())
    gitignore = (WORK / ".gitignore").read_text()
    privacy = all(tok in gitignore for tok in ("private/", "evidence/", "out/", "local.toml", "*.ipsw"))
    manifest = json.loads((PRIV / "evidence/manifest.json").read_text()) if (PRIV / "evidence/manifest.json").is_file() else {}
    report = {
        "unique_chip_id": {"status": "present" if chip_ok else "missing", "sha256_prefix": chip_hash,
                           "mode": str(CHIP.stat().st_mode & 0o777) if CHIP.is_file() else None},
        "private_evidence": {"status": manifest.get("status", "missing"),
                             "bundle_present": PACK.is_file(),
                             "bundle_bytes": PACK.stat().st_size if PACK.is_file() else 0,
                             "offline_files": len(manifest.get("offline_available", {})),
                             "pending_device": manifest.get("device_required_when_online", []),
                             "pending_uefi": manifest.get("uefi_required_separately", [])},
        "ipsw": {"build": board["ipsw"]["build"], "url": board["ipsw"]["url"],
                 "full_download_required": False},
        "data_route": {"direct_ufs": True, "ram_seed": False, "data_reset": False,
                       "required_artifact": "out/ufs-100g/unixnu-data.apfs[.json] (82 GiB)"},
        "root_pins": {"status": "verified" if tomllib.loads((WORK / "board.toml").read_text())["root"]
                      == tomllib.loads((Path("/home/rog/projects/macos-qvanise/caihong-base/board.toml")).read_text())["root"]
                      else "mismatch", "baseline": "26C62 mainline"},
        "data_image": {"status": "BLOCKED_ON_APFS_KERNEL",
                       "reason": "WSL2 /proc/filesystems has no apfs; mount -t apfs required by make_pad_data_linux.py",
                       "required": "out/ufs-100g/unixnu-data.apfs[.json] (82 GiB, generated on macOS runner or linux-apfs host)"},
        "prelink_hashes": {"status": "BLOCKED_ON_MACOS_RUNNER", "note": "never fabricate"},
        "local_bridge": {"status": "present" if (WORK / "local.toml").is_file() else "missing"},
        "gitignore_privacy": privacy,
    }
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
