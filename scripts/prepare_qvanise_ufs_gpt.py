#!/usr/bin/env python3
"""Prepare the qvanise one-time direct-UFS GPT/APFS initialization plan.

PLANNING ONLY: emits a verified partition plan plus backup/rollback commands.
This script never opens or writes a block device. Stage 1 does not modify GPT.
"""
import argparse
import json
from pathlib import Path
from qvanise_ufs_layout import (
    EXPECTED_GPT_SHA256, IPADOS_FAT_EXTENT, LBA_BYTES,
    USERDATA_ENTRY, USERDATA_FIRST_LBA, USERDATA_LAST_LBA, layout,
)

ROOT = Path(__file__).resolve().parents[1]


def plan():
    parts = layout()
    start = parts[0]["first_lba"]
    backup_end_lba = USERDATA_LAST_LBA + 1  # exclusive, GPT last_usable_lba + 1
    return {
        "device": "nubia Pad Pro NT01 (qvanise / PQ83P02)",
        "mode": "planning-only; no block device access",
        "prerequisite": [
            "Verify live model=NT01 device=PQ83P02 release=17 slot=_a",
            "Verify primary GPT (LBA 1..33, 4096 B) SHA256 == " + EXPECTED_GPT_SHA256,
            "Verify userdata is GPT entry " + str(USERDATA_ENTRY)
            + " with first=" + str(USERDATA_FIRST_LBA) + " last=" + str(USERDATA_LAST_LBA),
            "Back up primary and backup GPT tables and the tail 100 GiB boundary before any write",
            "Confirm ICE keyslot/LUN mapping on the UEFI side before enabling qvanise-ufs-ice",
        ],
        "lba_bytes": LBA_BYTES,
        "userdata": {
            "gpt_entry": USERDATA_ENTRY,
            "first_lba": USERDATA_FIRST_LBA,
            "last_lba": USERDATA_LAST_LBA,
        },
        "new_partitions": parts,
        "commands": {
            "verify_live_gpt": (
                "adb shell 'su -c \"dd if=/dev/block/sda bs=4096 skip=1 count=33 2>/dev/null | sha256sum\"'"
            ),
            "backup_primary_gpt": (
                "adb shell 'su -c \"dd if=/dev/block/sda bs=4096 skip=1 count=33 of=/data/local/tmp/gpt_primary.bak\"'"
            ),
            "backup_tail_boundary": (
                "adb shell 'su -c \"dd if=/dev/block/sda bs=4096 skip=" + str(start)
                + " count=1 of=/data/local/tmp/unixnu_tail_first.bak\"'"
            ),
            "ipados_fat_extent_left_alone": list(IPADOS_FAT_EXTENT),
        },
        "replaces": "data-reset=1 (RAM-disk seed era)",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=None, help="write plan JSON")
    args = parser.parse_args()
    text = json.dumps(plan(), indent=2)
    if args.output:
        args.output.write_text(text + "\n")
        print("wrote", args.output)
    else:
        print(text)


if __name__ == "__main__":
    main()
