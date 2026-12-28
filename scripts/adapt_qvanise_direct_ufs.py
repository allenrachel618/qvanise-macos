#!/usr/bin/env python3
"""Idempotent qvanise adaptation of caihong's SM8650 direct-UFS path.

Only direct-UFS / watchdog identifiers are renamed; QVANISE display, audio,
GPU and firmware board logic is intentionally left untouched for Stage 2.
Enforces the qvanise ICE safety gate (disabled until keyslot/LUN mapping is
verified on the UEFI side).
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

COMMON_FILES = [
    "package/KernelSupport.c",
    "package/SourceStorage.cpp",
    "package/DirectUfsData.inc",
    "package/PadUfsMcq.inc",
    "package/PadUfsIce.inc",
    "package/PadWatchdog.cpp",
    "package/PadGunyahWatchdog.h",
    "scripts/build_pad_storage_kernel.py",
    "scripts/build_pad_storage_payload.py",
    "scripts/build_pad_watchdog.py",
    "scripts/build_pad_source_storage.py",
    "scripts/stage_pad_charger.py",
]

DIRECT_UFS_FILES = {
    "package/DirectUfsData.inc",
    "package/PadUfsMcq.inc",
    "package/PadUfsIce.inc",
    "package/PadWatchdog.cpp",
    "package/PadGunyahWatchdog.h",
}

COMMON_RULES = [
    ("qvanise_ufs_", "qvanise_ufs_"),
    ("qvanise-ufs-", "qvanise-ufs-"),
    ("qvanise_watchdog", "qvanise_watchdog"),
    ("qvanise-watchdog", "qvanise-watchdog"),
    ("QVANISE UFS", "QVANISE UFS"),
    ("QVANISE IOWatchdog", "QVANISE IOWatchdog"),
]

LOCAL_RULES = [
    ("QVANISE", "QVANISE"),
    ("qvanise", "qvanise"),
]


def apply_rules(text, rules):
    counts = {}
    for old, new in rules:
        n = text.count(old)
        if n:
            text = text.replace(old, new)
            counts[old] = n
    return text, counts


def main():
    report = {"files": {}, "ice_gate": None}
    for rel in COMMON_FILES:
        path = ROOT / rel
        if not path.is_file():
            report["files"][rel] = {"error": "missing"}
            continue
        original = path.read_text()
        text, counts = apply_rules(original, COMMON_RULES)
        if rel in DIRECT_UFS_FILES:
            text, local = apply_rules(text, LOCAL_RULES)
            counts.update(local)
        if rel == "package/PadUfsIce.inc":
            old = "  uint32_t iceArg = 1;\n"
            new = ("  // qvanise NT01: ICE keyslot/LUN mapping is unverified; keep disabled\n"
                   "  // unless explicitly requested with qvanise-ufs-ice=1.\n"
                   "  uint32_t iceArg = 0;\n")
            if old in text:
                text = text.replace(old, new, 1)
                counts["ICE_DEFAULT_1_TO_0"] = 1
        if text != original:
            path.write_text(text)
        report["files"][rel] = {"replacements": counts, "changed": text != original}

    ice = (ROOT / "package/PadUfsIce.inc").read_text()
    report["ice_gate"] = {
        "default_disabled": "uint32_t iceArg = 0;" in ice,
        "boot_arg": 'PE_parse_boot_argn ("qvanise-ufs-ice"' in ice,
    }
    assert report["ice_gate"]["default_disabled"] and report["ice_gate"]["boot_arg"]
    out = ROOT / "logs/direct-ufs-adapt.json"
    out.parent.mkdir(exist_ok=True)
    out.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({"changed_files": sum(1 for v in report["files"].values() if v.get("changed")),
                      "ice_gate": report["ice_gate"], "report": str(out)}, indent=2))


if __name__ == "__main__":
    main()
