#!/usr/bin/env python3
"""Read-only evidence collection checklist and command generator for qvanise.

Default mode prints the exact read-only commands and expected checks.
With --emit-script, writes a reusable POSIX shell script for the Android side.
This tool NEVER runs device commands and NEVER writes to the device.
"""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXPECTED_GPT_SHA = "207fd4509333e3e073e279ebd5165675c76068bb5913a39e3d26ed82ab835b89"
BACKUP_GPT_LBA = 124002303
PART_HEADS = ("vbmeta_a", "boot_a", "init_boot_a", "dtbo_a", "vendor_boot_a", "vbmeta_system_a")


def commands():
    out = [
        ("baseline", "getprop ro.build.version.release; getprop sys.boot_completed; "
                     "getprop ro.boot.slot_suffix; getprop ro.product.model; getprop ro.product.device; id"),
        ("su_check", "su -c id"),
        ("gpt_primary", "su -c 'dd if=/dev/block/sda bs=4096 skip=1 count=33 2>/dev/null | sha256sum'"),
        ("gpt_backup", f"su -c 'dd if=/dev/block/sda bs=4096 skip={BACKUP_GPT_LBA} count=33 2>/dev/null | sha256sum'"),
        ("gpt_table", "su -c 'sgdisk -p /dev/block/sda'"),
        ("by_name", "su -c 'ls /dev/block/by-name/'"),
    ]
    for part in PART_HEADS:
        out.append(("head_" + part, f"su -c 'dd if=/dev/block/by-name/{part} bs=4096 count=1 2>/dev/null | sha256sum'"))
    out += [
        ("ufs_descriptors", "su -c 'for f in /sys/devices/platform/soc/1d84000.ufshc/device_descriptor/* "
                            "/sys/devices/platform/soc/1d84000.ufshc/geometry_descriptor/* "
                            "/sys/devices/platform/soc/1d84000.ufshc/capabilities/* "
                            "/sys/devices/platform/soc/1d84000.ufshc/qcom/*; do echo \"$f=$(cat $f)\"; done'"),
        ("ufs_dmesg", "su -c 'dmesg | grep -iE \"ufshc|ufs-|UFS |mcq|inline crypto|ice|keyslot\" | head -80'"),
        ("dtb_nodes", "su -c 'cat /proc/device-tree/model; echo; cat /proc/device-tree/compatible'"),
    ]
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--emit-script", type=Path, default=None)
    args = parser.parse_args()
    cmds = commands()
    if args.emit_script:
        lines = ["#!/system/bin/sh", "# qvanise read-only evidence collector (no writes, no flashing)",
                 "echo '=== qvanise read-only evidence ==='", "ID=0"]
        for name, cmd in cmds:
            lines += [f"echo '--- {name} ---'", cmd, "|| ID=1"]
        lines += [f"echo 'EXPECTED_GPT_PRIMARY_SHA={EXPECTED_GPT_SHA}'", "exit $ID"]
        args.emit_script.write_text("\n".join(lines) + "\n")
        print("wrote", args.emit_script)
    else:
        print(json.dumps({
            "mode": "read-only command generator (nothing executed)",
            "expected_gpt_primary_sha256": EXPECTED_GPT_SHA,
            "backup_gpt_lba": BACKUP_GPT_LBA,
            "redact": ["serialno", "IMEI", "MAC", "unique GUIDs"],
            "commands": [{"name": n, "command": c} for n, c in cmds],
        }, indent=2))


if __name__ == "__main__":
    main()
