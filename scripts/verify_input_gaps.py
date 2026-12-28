#!/usr/bin/env python3
"""Offline input-gap closure checker (redacted; never prints private values)."""
import hashlib
import json
import re
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WSL_WORK = Path("/home/rog/projects/macos-qvanise/qvanise-macos")
WSL_PRIV = Path("/home/rog/projects/macos-qvanise/private")
WORK = ROOT if (ROOT / "board.toml").is_file() else WSL_WORK
PRIV = ROOT / "private" if (ROOT / "private/evidence/manifest.json").is_file() else WSL_PRIV
PACK = PRIV / "qvanise-evidence-offline.tar.gz"
CHIP = PRIV / "unique-chip-id.txt"
# Public 26C62 IPSW volume pins (verified against caihong-base/board.toml [root]).
ROOT_PINS_26C62 = {
    "os_volume_uuid": "A1F403C5-3F35-493E-9265-223E2549ECF9",
    "os_image_sha256": "09751f838c922bc2fcd0f96263691e4e65935b12cc21255aabd0ed82421cc6db",
    "systemos_volume_uuid": "43687859-CAD9-420B-B162-FBF59D0D016C",
    "systemos_image_sha256": "f256a51d353572172d90366446f569b75ea23dd31b61453a086154e588c4a97c",
    "app_volume_uuid": "F6E84ED8-DAA3-4414-81E8-D96CF0DBFFBA",
    "app_image_sha256": "39d84bfdfb7ed778ee7e9b3340a20b2dbfe4bb4c9c092d47d0f5ffa9931b479e",
}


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
                      == ROOT_PINS_26C62 else "mismatch", "baseline": "26C62 mainline"},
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
