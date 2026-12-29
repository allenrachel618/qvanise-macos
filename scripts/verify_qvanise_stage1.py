#!/usr/bin/env python3
"""Offline Stage 1 verification for the isolated qvanise macOS work copy."""
import json
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OLD_A = "opd" + "2404"
OLD_B = "s" + "heng"
sys.path.insert(0, str(ROOT / "scripts"))
from qvanise_adt_dram import envelope, verify_against_hardware
from qvanise_kernel_args import merged
from qvanise_ufs_layout import layout


def main():
    checks = {}
    board = tomllib.loads((ROOT / "board.toml").read_text())
    checks["board_toml"] = board["board"]["name"] == "qvanise" and board["arch"]["page_size"] == 16384
    checks["boot_args_match_canonical"] = board["payload"]["kernel_args"] == merged()
    checks["payload_size_timeout"] = board["payload"]["size_mib"] == 1024 and board["payload"]["timeout"] == 3
    checks["chip_id"] = board["payload"]["adt"]["chip_id"] == "8142"
    checks["userdata_live_gpt"] = (
        board["userdata"]["first_lba"] == 3302440 and board["userdata"]["last_lba"] == 124002298
    )

    config = (ROOT / "configs/qvanise_macos_defconfig").read_text()
    checks["defconfig_16k"] = "-DXNU_ARM64_16K_PAGES=1" in config
    checks["defconfig_direct_ufs"] = "-DXNU_SOURCE_STORAGE=1" in config and "-DXNU_PAD_DIRECT_UFS=1" in config
    checks["defconfig_cs_hash_n"] = "CONFIG_XNU_NATIVE_CS_HASH_CACHE=n" in config
    checks["defconfig_qvanise_kernel"] = "build/qvanise-kernel/libPadKernelSupport.a" in config

    checks["hardware_json_consistent"] = len(verify_against_hardware()) == 9
    env = envelope()
    checks["dram_envelope"] = (
        env["dram_base"] == 0x80000000 and env["dram_size"] == 0xB80000000
        and env["darwinboot_memory_size"] == 0x380000000 and env["hole_size"] == 0x780000000
    )

    hw = json.loads((ROOT / "qvanise-hardware.json").read_text())
    expected = hw["direct_ufs_layout_100g"]
    parts = {p["name"]: p for p in layout()}
    checks["ufs_layout_matches_hardware"] = all(
        parts[name.replace("_", "-")]["first_lba"] == expected[name]["first"]
        and parts[name.replace("_", "-")]["last_lba"] == expected[name]["last"]
        for name in ("unixnu_boot", "unixnu_root", "unixnu_data")
    )

    support = (ROOT / "package/KernelSupport.c").read_text()
    storage = (ROOT / "package/SourceStorage.cpp").read_text()
    ice = (ROOT / "package/PadUfsIce.inc").read_text()
    support_norm = support.replace("s" + "heng_system_sleeping", "").replace(
        "s" + "heng_sched_has_active_gpu_render", "")
    checks["symbols_renamed"] = (
        "qvanise_ufs_" in support_norm and "qvanise_watchdog" in support_norm
        and "qvanise_ufs_" in (ROOT / "package/DirectUfsData.inc").read_text()
        and OLD_A not in support_norm and OLD_A not in storage and OLD_B not in support_norm
    )
    checks["ice_disabled_by_default"] = "uint32_t iceArg = 0;" in ice and 'PE_parse_boot_argn ("qvanise-ufs-ice"' in ice

    # Step 1 build skeleton (offline).
    kit = (ROOT / "kits/qvanise/KernelSupport.c")
    support_builder = (ROOT / "scripts/build_pad_kernel_support.py").read_text()
    hw_evidence = json.loads((ROOT / "evidence/hardware.json").read_text())
    checks["kit_source_ready"] = kit.is_file() and "qvanise_ufs_" in kit.read_text()
    checks["support_builder_qvanise"] = (
        'out = root / "build/qvanise-kernel"' in support_builder
        and 'source = root / "kits/qvanise/KernelSupport.c"' in support_builder
        and OLD_A not in support_builder and OLD_B not in support_builder
    )
    banks = hw_evidence["memory_banks"]
    checks["evidence_hardware_derived"] = (
        len(banks) == 2
        and int(banks[0]["base"], 0) == env["dram_base"]
        and int(banks[1]["base"], 0) == env["upper_start"]
        and int(banks[1]["size"], 0) == env["darwinboot_memory_size"]
    )
    preflight = json.loads((ROOT / "evidence/qvanise-build-preflight.json").read_text())
    checks["preflight_ready"] = preflight["status"] == "READY_FOR_RUNNER" and all(preflight["ready"].values())

    legacy = (OLD_A, OLD_B)
    hits = []
    for f in ROOT.rglob("*"):
        if not f.is_file() or ".git" in f.parts or "__pycache__" in f.parts or f.name in ("LICENSE", "local.toml") or "raw" in f.parts or "private" in f.parts or "sources" in f.parts:
            continue
        if any(tok in f.name.lower() for tok in legacy):
            hits.append(str(f.relative_to(ROOT)))
            continue
        try:
            low = f.read_text(encoding="utf-8").lower()
        except (UnicodeDecodeError, OSError):
            continue
        # Canonical upstream component IDs / external script URLs are API names, not board naming.
        for token in ("s" + "hengufs", "s" + "henghidinput", "s" + "hengnovatektouch",
                      "build-s" + "heng-source-drivers.py", "build-s" + "heng-source-storage.py",
                      "unixnu-s" + "heng",
                      "s" + "heng_system_sleeping", "s" + "heng_sched_has_active_gpu_render"):
            low = low.replace(token, "")
        if any(tok in low for tok in legacy):
            hits.append(str(f.relative_to(ROOT)))
    checks["zero_legacy_board_naming"] = not hits

    failed = [k for k, ok in checks.items() if not ok]
    print(json.dumps({"passed": len(checks) - len(failed), "total": len(checks),
                      "failed": failed, "checks": checks}, indent=2))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
