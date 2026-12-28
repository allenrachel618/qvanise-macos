#!/usr/bin/env python3
"""Backup stock boot_a, install unified 3-OS sda15 boot.fat, test via fastboot boot, and flash boot_a."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from install_pad_ufs import read_json, require, root_command, verify_boot_gpt
from prepare_pad_ufs_gpt import PadRecoveryADB

DEVICE = read_json(ROOT / "device.json")
SERIAL = DEVICE["adb_serial"]
MULTIBOOT_DIR = ROOT / "out/multiboot"
STOCK_BOOT_BACKUP = MULTIBOOT_DIR / "stock-boot-a.img"
STOCK_BOOT_RECEIPT = MULTIBOOT_DIR / "stock-boot-a.json"
UEFI_BOOT_IMG = MULTIBOOT_DIR / "caihong-multiboot-boot.img"
UEFI_BOOT_A_AVB_IMG = MULTIBOOT_DIR / "caihong-multiboot-boot-a-avb.img"
BOOT_FAT_IMG = MULTIBOOT_DIR / "boot.fat"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def bound(cmd: str) -> str:
    return root_command(
        f'[ "$(getprop ro.serialno):$(getprop ro.product.model)" = "{SERIAL}:{DEVICE["label"]}" ]; {cmd}'
    )


def check_adb_android() -> PadRecoveryADB:
    adb = PadRecoveryADB()
    identity = adb.shell("getprop ro.product.model; getprop ro.boot.serialno; getprop sys.boot_completed").split()
    require(identity == [DEVICE["label"], SERIAL, "1"], "bound QVANISE Android has not completed boot over ADB")
    slot = adb.shell("getprop ro.boot.slot_suffix").strip()
    locked = adb.shell("getprop ro.boot.flash.locked").strip()
    require(slot == "_a" and locked == "0", f"expected unlocked slot _a, got slot={slot!r} locked={locked!r}")
    return adb


def check_fastboot() -> list[str]:
    fb = ["fastboot", "-s", SERIAL]
    for key, expected in [("serialno", SERIAL), ("product", "pineapple"), ("unlocked", "yes")]:
        reply = subprocess.check_output(fb + ["getvar", key], text=True, stderr=subprocess.STDOUT, timeout=30)
        require(
            re.search(rf"(?m)^(?:\(bootloader\)\s*)?{key}:\s*{re.escape(expected)}\s*$", reply),
            f"bound Fastboot {key} mismatch: {reply.strip()}",
        )
    return fb


def backup_boot_a(adb: PadRecoveryADB) -> Path:
    MULTIBOOT_DIR.mkdir(parents=True, exist_ok=True)
    dev_path = adb.shell(bound("readlink -f /dev/block/by-name/boot_a")).strip()
    size_bytes = int(adb.shell(bound(f"blockdev --getsize64 {dev_path}")).strip())
    device_sha = adb.shell(bound(f"sha256sum {dev_path} | cut -d ' ' -f 1")).strip()
    require(len(device_sha) == 64, f"invalid device sha256: {device_sha}")

    if STOCK_BOOT_BACKUP.is_file() and STOCK_BOOT_RECEIPT.is_file():
        receipt = read_json(STOCK_BOOT_RECEIPT)
        if sha256_file(STOCK_BOOT_BACKUP) == receipt["sha256"]:
            print(f"Existing verified stock boot_a backup preserved: {STOCK_BOOT_BACKUP} ({receipt['sha256'][:16]}...)")
            if device_sha != receipt["sha256"]:
                print(f"Note: live boot_a ({device_sha[:16]}...) differs from original backup ({receipt['sha256'][:16]}...).")
            return STOCK_BOOT_BACKUP

    print(f"Backing up live boot_a ({dev_path}, {size_bytes} bytes) from {SERIAL}...", flush=True)
    tmp = STOCK_BOOT_BACKUP.with_suffix(".img.tmp")
    with tmp.open("wb") as out:
        proc = subprocess.Popen(
            ["adb", "-s", SERIAL, "exec-out", bound(f"cat {dev_path}")],
            stdout=out,
        )
        require(proc.wait() == 0, "failed reading boot_a over ADB")
    require(tmp.stat().st_size == size_bytes, f"backup size mismatch: {tmp.stat().st_size} != {size_bytes}")
    local_sha = sha256_file(tmp)
    require(local_sha == device_sha, f"backup SHA-256 mismatch: {local_sha} != {device_sha}")
    tmp.replace(STOCK_BOOT_BACKUP)

    header = STOCK_BOOT_BACKUP.read_bytes()[:4096 + 64]
    require(header[:8] == b"ANDROID!", "live boot_a does not start with ANDROID! magic")
    kernel_magic = int.from_bytes(header[4096 + 0x38 : 4096 + 0x3C], "little")
    require(kernel_magic == 0x644D5241, f"live boot_a kernel is not a stock ARM64 Linux Image (magic={kernel_magic:#x})")

    receipt = {
        "serial": SERIAL,
        "partition": dev_path,
        "size_bytes": size_bytes,
        "sha256": local_sha,
        "backup_path": str(STOCK_BOOT_BACKUP),
    }
    STOCK_BOOT_RECEIPT.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(f"Verified stock boot_a backup saved: {STOCK_BOOT_BACKUP} (SHA-256 {local_sha})")
    return STOCK_BOOT_BACKUP


def flash_sda15(adb: PadRecoveryADB, boot_fat: Path) -> None:
    verify_boot_gpt(adb, ROOT / "out/ufs-370g/reviewed")
    require(boot_fat.is_file() and boot_fat.stat().st_size == 1024 << 20, f"invalid 1 GiB boot.fat: {boot_fat}")
    expected = sha256_file(boot_fat)
    print(f"Streaming {boot_fat} ({expected[:16]}...) to /dev/block/sda15...", flush=True)
    with subprocess.Popen(["gzip", "-1c", str(boot_fat)], stdout=subprocess.PIPE) as gz:
        try:
            adb.run(
                "shell",
                "-T",
                bound("gzip -dc | dd of=/dev/block/sda15 bs=4M conv=fsync status=none"),
                stdin=gz.stdout,
                timeout=300,
            )
        finally:
            gz.stdout.close()
        require(gz.wait() == 0, "gzip compression failed")
    actual = adb.shell(bound("sha256sum /dev/block/sda15 | cut -d ' ' -f 1")).strip()
    require(actual == expected, f"sda15 readback SHA-256 mismatch: {actual} != {expected}")
    print(f"sda15 SHA-256 verified: {actual}")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--backup-and-stage", action="store_true",
                      help="Backup live stock boot_a, re-stage unified 3-OS boot.fat with live boot_a kernel, and flash sda15")
    mode.add_argument("--fastboot-test", action="store_true",
                      help="Temporarily boot caihong-multiboot-boot.img via fastboot boot (does not modify boot_a)")
    mode.add_argument("--flash-boot-a", action="store_true",
                      help="Flash caihong-multiboot-boot.img to boot_a (requires verified stock boot_a backup)")
    mode.add_argument("--restore-boot-a", action="store_true",
                      help="Restore verified stock-boot-a.img back to boot_a")
    ap.add_argument("--reboot-to-fastboot", action="store_true",
                    help="With --fastboot-test or --flash-boot-a, reboot from ADB Android into fastboot first")
    ap.add_argument("--uefi-image", type=Path, default=None,
                    help="Override UEFI image (default: caihong-multiboot-boot.img for --fastboot-test, caihong-multiboot-boot-a-avb.img for --flash-boot-a)")
    ap.add_argument("--boot-fat", type=Path, default=BOOT_FAT_IMG)
    args = ap.parse_args()

    if args.backup_and_stage:
        adb = check_adb_android()
        backup = backup_boot_a(adb)
        subprocess.run(
            [
                sys.executable,
                str(ROOT / "scripts/stage_pad_multiboot.py"),
                "--android-boot",
                str(backup),
                "--output",
                str(args.boot_fat),
            ],
            check=True,
        )
        flash_sda15(adb, args.boot_fat)
        return

    if args.reboot_to_fastboot:
        check_adb_android()
        subprocess.run(["adb", "-s", SERIAL, "reboot", "bootloader"], check=True, timeout=15)

    fb = check_fastboot()

    if args.fastboot_test:
        uefi_img = args.uefi_image or UEFI_BOOT_IMG
        require(uefi_img.is_file(), f"missing UEFI boot image: {uefi_img}")
        print(f"Temporary fastboot boot: {uefi_img} (SHA-256 {sha256_file(uefi_img)})")
        subprocess.run(fb + ["boot", str(uefi_img)], check=True, timeout=60)
        return

    if args.flash_boot_a:
        require(STOCK_BOOT_BACKUP.is_file() and STOCK_BOOT_RECEIPT.is_file(),
                "refusing to flash boot_a without a verified stock-boot-a.img backup")
        receipt = read_json(STOCK_BOOT_RECEIPT)
        require(sha256_file(STOCK_BOOT_BACKUP) == receipt["sha256"],
                "stock-boot-a.img backup SHA-256 mismatch!")
        uefi_img = args.uefi_image or UEFI_BOOT_A_AVB_IMG
        require(uefi_img.is_file(), f"missing UEFI boot_a image: {uefi_img}")
        uefi_sha = sha256_file(uefi_img)
        print(f"Flashing boot_a with {uefi_img} (SHA-256 {uefi_sha})...")
        subprocess.run(fb + ["flash", "boot_a", str(uefi_img)], check=True, timeout=60)
        print("boot_a flashed! Rebooting tablet into single-slot multi-OS boot menu...")
        subprocess.run(fb + ["reboot"], check=True, timeout=15)
        return

    if args.restore_boot_a:
        require(STOCK_BOOT_BACKUP.is_file() and STOCK_BOOT_RECEIPT.is_file(), "missing stock boot_a backup")
        receipt = read_json(STOCK_BOOT_RECEIPT)
        require(sha256_file(STOCK_BOOT_BACKUP) == receipt["sha256"], "stock-boot-a.img backup SHA-256 mismatch!")
        print(f"Restoring stock boot_a from {STOCK_BOOT_BACKUP} (SHA-256 {receipt['sha256']})...")
        subprocess.run(fb + ["flash", "boot_a", str(STOCK_BOOT_BACKUP)], check=True, timeout=60)
        subprocess.run(fb + ["reboot"], check=True, timeout=15)
        return


if __name__ == "__main__":
    main()
