#!/usr/bin/env python3
"""qvanise NT01 direct-UFS layout constants derived from live read-only evidence.

Source: macos-qvanise/qvanise-hardware.json (2026-12-28, HyperOS 17, KernelSU
read-only /dev/block/sda GPT LBA1..33). LBA unit is 4096 bytes.

This module is planning/verification only. It never writes to a block device.
"""
import json
from pathlib import Path

LBA_BYTES = 4096
GIB = 1 << 30

USERDATA_ENTRY = 12
USERDATA_FIRST_LBA = 3302440   # 0x326428
USERDATA_LAST_LBA = 124002298  # 0x7641ffa

PARTITIONS = (
    ("unixnu-boot", 1 * GIB // LBA_BYTES),
    ("unixnu-root", 17 * GIB // LBA_BYTES),
    ("unixnu-data", 82 * GIB // LBA_BYTES),
)

EXPECTED_GPT_SHA256 = "207fd4509333e3e073e279ebd5165675c76068bb5913a39e3d26ed82ab835b89"
IPADOS_FAT_EXTENT = (19369768, 19397000)  # 26208 blocks, left untouched on device


def layout():
    total = sum(blocks for _, blocks in PARTITIONS)
    start = USERDATA_LAST_LBA - total + 1
    if start <= USERDATA_FIRST_LBA:
        raise ValueError("100 GiB layout does not fit inside measured userdata")
    out = []
    cursor = start
    for name, blocks in PARTITIONS:
        out.append({
            "name": name,
            "first_lba": cursor,
            "last_lba": cursor + blocks - 1,
            "first_hex": hex(cursor),
            "last_hex": hex(cursor + blocks - 1),
            "blocks": blocks,
            "gib": blocks * LBA_BYTES / GIB,
        })
        cursor += blocks
    assert cursor - 1 == USERDATA_LAST_LBA
    return out


def main():
    print(json.dumps({
        "device": "nubia Pad Pro NT01 (qvanise / PQ83P02)",
        "lba_bytes": LBA_BYTES,
        "userdata": {
            "gpt_entry": USERDATA_ENTRY,
            "first_lba": USERDATA_FIRST_LBA,
            "last_lba": USERDATA_LAST_LBA,
            "gib": round((USERDATA_LAST_LBA - USERDATA_FIRST_LBA + 1) * LBA_BYTES / GIB, 3),
        },
        "partitions": layout(),
        "expected_live_gpt_sha256": EXPECTED_GPT_SHA256,
        "ipados_fat_extent_untouched": IPADOS_FAT_EXTENT,
    }, indent=2))


if __name__ == "__main__":
    main()
