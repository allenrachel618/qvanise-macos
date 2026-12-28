#!/usr/bin/env python3
"""qvanise 16 KiB ADT DRAM envelope patcher.

Mirrors caihong build_pad_storage_payload.py direct_adt() but uses the live
qvanise /proc/iomem memory banks. The ADT only carries the address envelope;
DarwinBoot excludes the 30 GiB address hole and firmware-owned pages using
owned_memory_excluded_ranges / owned_memory_outside_ranges.
"""
import json
import struct
from pathlib import Path

INITIAL_BASE = 0x80000000
INITIAL_SIZE = 0x80000000
LOW_BASE = 0x80000000
UPPER_START = 0x880000000
HIGH_END = 0xC00000000
HOLE_BASE = 0x100000000
HOLE_END = 0x880000000
HARDWARE = Path(__file__).resolve().parents[1] / "qvanise-hardware.json"
if not HARDWARE.is_file():
    HARDWARE = Path(__file__).resolve().parents[2] / "notes" / "qvanise-hardware.json"


def envelope():
    return {
        "initial_base": INITIAL_BASE,
        "initial_size": INITIAL_SIZE,
        "dram_base": LOW_BASE,
        "dram_size": HIGH_END - LOW_BASE,          # 0xb80000000 (spans the 30 GiB hole)
        "upper_start": UPPER_START,
        "high_end": HIGH_END,
        "darwinboot_memory_size": HIGH_END - UPPER_START,  # 0x380000000 (14 GiB)
        "hole_base": HOLE_BASE,
        "hole_end": HOLE_END,
        "hole_size": HOLE_END - HOLE_BASE,         # 0x780000000 (30 GiB)
    }


def verify_against_hardware(path=HARDWARE):
    data = json.loads(Path(path).read_text())
    ram = data["ram"]
    env = envelope()
    checks = {
        "low_window.base": int(ram["low_window"]["base"], 0) == env["dram_base"],
        "high_window.base": int(ram["high_window"]["base"], 0) == env["upper_start"],
        "high_window.end": int(ram["high_window"]["end_exclusive"], 0) == env["high_end"],
        "dram_size": int(ram["dram_size_spanning_hole"], 0) == env["dram_size"],
        "address_hole.base": int(ram["address_hole"]["base"], 0) == env["hole_base"],
        "address_hole.end": int(ram["address_hole"]["end_exclusive"], 0) == env["hole_end"],
        "darwinboot_memory_size": int(ram["darwinboot_memory_size"], 0) == env["darwinboot_memory_size"],
        "initial_handoff_bank": (
            int(ram["initial_handoff_bank"]["base"], 0) == env["initial_base"]
            and int(ram["initial_handoff_bank"]["size"], 0) == env["initial_size"]
        ),
        "high_bank_equals_caihong_bound": env["darwinboot_memory_size"] == 0x380000000,
    }
    failed = [name for name, ok in checks.items() if not ok]
    if failed:
        raise AssertionError("hardware.json mismatch: " + ", ".join(failed))
    return checks


def patch_adt_dram(encoded, initial_base=INITIAL_BASE, initial_size=INITIAL_SIZE):
    """Replace dram-base / dram-size / darwinboot-memory-size inside generated ADT bytes."""
    env = envelope()
    if initial_base != env["initial_base"] or initial_size != env["initial_size"]:
        raise ValueError("ADT handoff bank does not match qvanise initial_handoff_bank")
    for name, old, value in (
        (b"dram-base", initial_base, env["dram_base"]),
        (b"dram-size", initial_size, env["dram_size"]),
        (b"darwinboot-memory-size", initial_size, env["darwinboot_memory_size"]),
    ):
        before = struct.pack("<32sIQ", name, 8, old)
        if encoded.count(before) != 1:
            raise SystemExit("Unexpected generated ADT record " + name.decode())
        encoded = encoded.replace(before, struct.pack("<32sIQ", name, 8, value), 1)
    return encoded


def main():
    checks = verify_against_hardware()
    env = envelope()
    # Round-trip test on synthetic ADT records.
    sample = b"".join(
        struct.pack("<32sIQ", name, 8, env["initial_base"] if name != b"dram-size" else env["initial_size"])
        for name in (b"dram-base", b"dram-size", b"darwinboot-memory-size")
    )
    patched = patch_adt_dram(sample)
    expected = b"".join(
        struct.pack("<32sIQ", name, 8, value)
        for name, value in (
            (b"dram-base", env["dram_base"]),
            (b"dram-size", env["dram_size"]),
            (b"darwinboot-memory-size", env["darwinboot_memory_size"]),
        )
    )
    assert patched == expected, "ADT DRAM patch round-trip failed"
    print(json.dumps({
        "envelope": {k: hex(v) for k, v in env.items()},
        "hardware_checks": checks,
        "adt_roundtrip": "PASS",
    }, indent=2))


if __name__ == "__main__":
    main()
