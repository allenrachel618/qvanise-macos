#!/usr/bin/env python3
"""Offline preflight for the qvanise macOS runner build.

Generates evidence/hardware.json in caihong's memory_banks format from the
live qvanise /proc/iomem evidence, and emits a blocking-input report. Never
fabricates Apple-derived or private vendor artifacts.
"""
import json
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "evidence"


def derive_hardware():
    src = json.loads((ROOT / "qvanise-hardware.json").read_text())
    ram = src["ram"]
    low = ram["low_window"]
    high = ram["high_window"]
    handoff = ram["initial_handoff_bank"]
    obj = {
        "device": src["device"],
        "cpus": src["cpus"],
        "derived_from": "qvanise-hardware.json (live HyperOS 17 read-only /proc/iomem)",
        "memory_banks": [
            {"base": low["base"], "size": low["size"]},
            {"base": high["base"], "size": high["size"]},
        ],
        "initial_handoff_bank": {"base": handoff["base"], "size": handoff["size"]},
        "address_hole": ram["address_hole"],
        "dram_base": ram["dram_base"],
        "dram_size_spanning_hole": ram["dram_size_spanning_hole"],
        "darwinboot_memory_size": ram["darwinboot_memory_size"],
        "note": "Two banks separated by a 30 GiB hole; DarwinBoot excludes the hole via owned-memory ranges.",
    }
    EVIDENCE.mkdir(exist_ok=True)
    (EVIDENCE / "hardware.json").write_text(json.dumps(obj, indent=2) + "\n")
    return obj


def main():
    hw = derive_hardware()
    ready_paths = [
        "board.toml",
        "configs/qvanise_macos_defconfig",
        "kits/qvanise/KernelSupport.c",
        "qvanise-hardware.json",
        "evidence/hardware.json",
        "scripts/build_pad_kernel_support.py",
        "scripts/qvanise_adt_dram.py",
        "scripts/verify_qvanise_stage1.py",
    ]
    runner_paths = [
        "evidence/root-policy-build.json",
        "evidence/seed-macos-data.json",
        "out/ufs-100g/unixnu-data.apfs",
        "out/ufs-100g/unixnu-data.apfs.json",
        "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/bsd_init.o.json",
        "sources/UniXNU",
    ]
    ready = {p: (ROOT / p).exists() for p in ready_paths}
    missing_runner = [p for p in runner_paths if not (ROOT / p).exists()]
    result = {
        "host_only_bridge_present": (ROOT / "local.toml").is_file(),
        "stage": "stage1-build-preflight",
        "hardware_banks": hw["memory_banks"],
        "high_bank_span": hex(0xC00000000 - 0x880000000),
        "ready": ready,
        "missing_private_or_runner_inputs": missing_runner,
        "required_secret": "UNIXNU_UNIQUE_CHIP_ID (8 hex chars, macOS runner only)",
        "runner_only_tools": ["xcrun ar", "Xcode 26.6 arm64e clang/linker", "xcrun --sdk iphoneos mig", "hdiutil / APFS", "root ditto from /System/Library/Templates/Data"],
        "do_not_fabricate": ["kernelcache_sha256", "early_security_init", "root-policy-build.json", "Data seed volume UUID"],
        "status": "READY_FOR_RUNNER" if all(ready.values()) else "INCOMPLETE_OFFLINE_SETUP",
    }
    (EVIDENCE / "qvanise-build-preflight.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
