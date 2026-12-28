#!/usr/bin/env python3
"""Stage a 1 GiB iPadOS 27 boot.fat payload for QVANISE with full 4-layer hardware watchdog."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid

PAD_ROOT = Path("/root/unixnuPad")
IPADOS_ROOT = PAD_ROOT / "ipados27"
CORE = PAD_ROOT / "sources/UniXNU"
sys.path.insert(0, str(CORE / "scripts"))
sys.path.insert(0, str(PAD_ROOT / "scripts"))

from unixnu import cli, devicetree, payload as unixnu_payload
from unixnu.config import Context
from build_pad_storage_payload import inspect_native_bootstrap, write_ufs_fat
from build_pad_bluetooth import add_bluetooth_properties
from pad_adt_identity import add_board_serial_number, add_board_soc_name, add_board_syscfg_v2, bound_adb_serial
from prepare_pad_touch_inputs import probe_firmware

UNIQUE_CHIP_ID = os.environ.get("QVANISE_UNIQUE_CHIP_ID") or f"00000000{bound_adb_serial().lower()}"
EPOCH = 315532800


def sha256_file(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def asn1_elem(data, pos):
    tag = data[pos]
    pos += 1
    ln = data[pos]
    pos += 1
    if ln & 0x80:
        n = ln & 0x7F
        ln = int.from_bytes(data[pos:pos + n], "big")
        pos += n
    return tag, data[pos:pos + ln], pos + ln


def unwrap_im4p(path):
    raw = Path(path).read_bytes()
    tag, body, _ = asn1_elem(raw, 0)
    if tag != 0x30:
        raise SystemExit(f"Invalid ASN.1 sequence in {path}")
    pos = 0
    _, magic, pos = asn1_elem(body, pos)
    if magic != b"IM4P":
        raise SystemExit(f"Not an IM4P file: {path}")
    _, _kind, pos = asn1_elem(body, pos)
    _, _desc, pos = asn1_elem(body, pos)
    otag, payload, _ = asn1_elem(body, pos)
    if otag != 0x04:
        raise SystemExit(f"Missing IM4P payload octet string in {path}")
    return payload


def valid_trust_bundle(data):
    count = struct.unpack_from("<I", data)[0]
    if not 0 < count <= 128:
        return False
    for index in range(count):
        start = struct.unpack_from("<I", data, 4 + 4 * index)[0]
        end = struct.unpack_from("<I", data, 8 + 4 * index)[0] if index + 1 < count else len(data)
        if start < 4 + 4 * count or start & 3 or end > len(data) or end - start < 24:
            return False
        if struct.unpack_from("<I", data, start)[0] != 2:
            return False
        entries = struct.unpack_from("<I", data, start + 20)[0]
        if end - start != 24 + entries * 24:
            return False
        for entry in range(entries):
            at = start + 24 + entry * 24
            if not 1 <= data[at + 20] <= 4 or (entry and data[at - 24:at - 4] >= data[at:at + 20]):
                return False
    return True


def build_trust_bundle(ipsw_info, extra_cdhashes, out_path):
    static_mod = unwrap_im4p(ipsw_info["small_components"]["StaticTrustCache"])
    system_mod = unwrap_im4p(ipsw_info["small_components"]["Cryptex1,SystemTrustCache"])
    app_mod = unwrap_im4p(ipsw_info["small_components"]["Cryptex1,AppTrustCache"])

    app_entries = struct.unpack_from("<I", app_mod, 20)[0]
    if struct.unpack_from("<I", app_mod)[0] != 2 or len(app_mod) != 24 + app_entries * 24:
        raise SystemExit("Invalid AppTrustCache version-2 module")
    app_hashes = [app_mod[24 + 24 * i:24 + 24 * i + 20] for i in range(app_entries)]

    owner_hashes = []
    for hx in extra_cdhashes:
        h = bytes.fromhex(hx)
        if len(h) != 20:
            raise SystemExit(f"Unexpected CDHash length: {hx}")
        owner_hashes.append(h)

    hashes = sorted({*owner_hashes, *app_hashes})
    ident = uuid.uuid5(uuid.NAMESPACE_URL, "org.unixnu.qvanise.ipados27:" + "".join(h.hex() for h in hashes))
    own_mod = struct.pack("<I16sI", 2, ident.bytes, len(hashes)) + b"".join(
        h + bytes([2, 0, 0, 0]) for h in hashes
    )
    modules = [own_mod, static_mod, system_mod]
    cursor = 4 + 4 * len(modules)
    starts = []
    for m in modules:
        starts.append(cursor)
        cursor += len(m)
    bundle = struct.pack(f"<{1 + len(modules)}I", len(modules), *starts) + b"".join(modules)
    if not valid_trust_bundle(bundle):
        raise SystemExit("Generated trust bundle failed DarwinBoot ValidTrustCaches check!")
    out_path.write_bytes(bundle)
    return len(hashes)


def build_gpu_addon(out_path):
    plugin_dir = IPADOS_ROOT / "out/gpu/linux-native-metal-ios27/staging"
    wp_bg = IPADOS_ROOT / "out/wallpaper/background"
    wp_fl = IPADOS_ROOT / "out/wallpaper/floating"
    if out_path.exists():
        out_path.unlink()
    base_addon = out_path.with_suffix(".base.bin")
    base_addon.unlink(missing_ok=True)
    cmd = [
        sys.executable,
        str(CORE / "scripts/make-gpu-addon.py"),
        "--no-daemon",
        "--publish",
        "--prefix",
        "addons",
    ]
    if wp_bg.is_dir():
        cmd += ["--wallpaper", str(wp_bg)]
    if wp_fl.is_dir():
        cmd += ["--wallpaper-floating", str(wp_fl)]
    cmd.append(str(base_addon))
    env = dict(os.environ, ADRENO_PLUGIN_DIR=str(plugin_dir))
    subprocess.run(cmd, env=env, check=True)
    if base_addon.read_bytes()[:8] != b"NGPUADD2":
        raise SystemExit(f"Invalid NGPUADD2 magic in {base_addon}")

    extra_dirs = []
    audio_driver = IPADOS_ROOT / "out/audio-hal/QvaniseAudio.driver"
    if audio_driver.is_dir():
        extra_dirs += ["audio/QvaniseAudio.driver", str(audio_driver)]
    wireless_rep_path = IPADOS_ROOT / "out/wireless-runtime/report.json"
    if wireless_rep_path.is_file():
        wrep = json.loads(wireless_rep_path.read_text())
        for prefix, rel in wrep["directories"].items():
            extra_dirs += [prefix, str(IPADOS_ROOT / "out/wireless-runtime" / rel)]
    if extra_dirs:
        subprocess.run(
            [sys.executable, str(CORE / "scripts/addon-add-dir.py"), str(base_addon), str(out_path), *extra_dirs],
            check=True,
        )
        base_addon.unlink(missing_ok=True)
    else:
        base_addon.replace(out_path)
    if out_path.read_bytes()[:8] != b"NGPUADD2":
        raise SystemExit(f"Invalid NGPUADD2 magic in {out_path}")


def build_adt(ctx, window_seconds, out_path, minimal=False, resident=False):
    # Ensure QVANISE hardware defaults + touch firmware + machine timeouts
    defaults = ctx.board.setdefault("adt", {}).setdefault("defaults", {})
    defaults_u32 = defaults.setdefault("u32", {})
    defaults_u32.pop("qvanise-stay-in-macos", None)
    defaults_u32.update({
        "sleep-disabled": 1,
        "vmm-present": 1,
        "kern.maxvnodes": 65536,
        "qvanise-desktop-window-seconds": int(window_seconds),
    })
    if resident:
        defaults_u32["qvanise-stay-in-macos"] = 1
    if not minimal:
        defaults_u32.update({
            "qvanise-dpu-vblank": 1,
            "qvanise-dpu-scanout": 2,
            "qvanise-panel-120hz": 1,
            "qvanise-touch-transport": 1,
            "qvanise-pogo-keyboard": 1,
            "qvanise-power-button-wake": 1,
            "qvanise-wifi-pcie": 4,
            "qvanise-gpu-stock-dvfs": 1,
            "qvanise-gpu-average-bw": 1,
            "qvanise-gpu-system-cache": 1,
        })

    # Add Novatek NT36532 touch firmware into /chosen
    fw_meta = json.loads((PAD_ROOT / "evidence/qvanise-touch-transport.json").read_text())["production_firmware"]
    container = (PAD_ROOT / fw_meta["container_file"]).read_bytes()
    size, = struct.unpack_from("<I", container, 12)
    fw_img = container[fw_meta["payload_offset"]:fw_meta["payload_offset"] + size]
    if size != fw_meta["payload_bytes"] or hashlib.sha256(fw_img).hexdigest() != fw_meta["payload_sha256"]:
        raise SystemExit("Touch firmware SHA-256 mismatch")

    chosen = ctx.board["adt"].setdefault("chosen", {})
    chosen_bytes = chosen.setdefault("bytes", {})
    chosen_bytes["qvanise-nt36532-fw"] = fw_img.hex()
    chosen_bytes["qvanise-nt36532-probe-fw"] = probe_firmware().hex()

    # SMP hygiene limits matching caihong
    mt = chosen.setdefault("machine-timeouts", {})
    mt.setdefault("u64", {}).update({
        "sched-preemption": 25_000_000_000,
        "sched-preemption-b": 25_000_000_000,
        "interrupt-masked": 35_500_000_000,
        "interrupt-masked-b": 35_500_000_000,
    })
    mt.setdefault("u32", {})["sched-preemption-disable-mode"] = 1

    # Ensure DarwinBoot excluded/outside/loader_inputs tables are allocated
    ctx.board["payload"]["adt"].update(
        owned_memory_excluded_ranges=64,
        owned_memory_outside_ranges=64,
        loader_inputs=True,
    )

    # Compile hardware DTS -> DTB -> ADT
    dtb = devicetree.compile_hardware(ctx)
    encoded = devicetree.generate(
        dtb,
        ctx.board,
        unique_chip_id=UNIQUE_CHIP_ID,
        data=False,
        trust=True,
        addon=True,
        root_policies=True,
    )

    # Patch DRAM envelope to QVANISE full 16 GiB memory map (exact match to build_pad_storage_payload.py)
    inventory = json.loads((PAD_ROOT / "evidence/hardware.json").read_text())
    banks = [(int(item["base"], 0), int(item["size"], 0)) for item in inventory["memory_banks"]]
    low = min(start for start, _ in banks)
    upper_start = min(start for start, _ in banks if start >= 1 << 32)
    high = max(start + size for start, size in banks)
    if high - upper_start != 0x380000000:
        raise SystemExit(f"Unexpected QVANISE upper memory span: {high - upper_start:#x}")
    selected = inventory["initial_handoff_bank"]
    initial_base, initial_size = int(selected["base"], 0), int(selected["size"], 0)
    configured_owned = int(str(ctx.board["payload"]["adt"]["owned_memory_size"]), 0)

    for prop_name, old_val, new_val in (
        (b"dram-base", initial_base, low),
        (b"dram-size", initial_size, high - low),
        (b"darwinboot-memory-size", configured_owned, high - upper_start),
    ):
        before = struct.pack("<32sIQ", prop_name, 8, old_val)
        if encoded.count(before) != 1:
            raise SystemExit(f"Unexpected ADT record for {prop_name.decode()} (old={old_val:#x})")
        encoded = encoded.replace(before, struct.pack("<32sIQ", prop_name, 8, new_val), 1)

    buf = bytearray(encoded)
    add_board_serial_number(buf)
    add_board_syscfg_v2(buf)
    add_board_soc_name(buf)
    if not minimal:
        add_bluetooth_properties(buf, encoding=1, use_stock_address=True)
    raw = bytes(buf)
    if not resident and b"qvanise-stay-in-macos" in raw:
        raise SystemExit("SAFETY ABORT: qvanise-stay-in-macos must NOT be present without --resident!")
    out_path.write_bytes(raw)
    return low, high, upper_start


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default="v001", help="Staged version directory name (e.g. v001)")
    parser.add_argument("--window-seconds", type=int, default=180, help="Bounded hardware watchdog window in seconds")
    parser.add_argument("--extra-arg", action="append", default=[], help="Additional kernel boot-arg")
    parser.add_argument("--minimal", action="store_true", help="Minimal boot-trace-only args to bisect early boot")
    parser.add_argument("--resident", action="store_true", help="Stay in iPadOS 27 desktop (keep 4-layer hardware WDT armed for real hangs/panics)")
    args = parser.parse_args()

    out_dir = IPADOS_ROOT / "out" / args.version
    out_dir.mkdir(parents=True, exist_ok=True)

    # Load Context to merge ipados-27.0.1-24A446 profile + board.toml
    cli_args = cli.parser().parse_args(["build", "payload", "-D", str(IPADOS_ROOT), "--os", "ipados-27"])
    ctx = Context(cli_args)
    rel_work = ctx.work.relative_to(ctx.out_root)
    ctx.out_root = IPADOS_ROOT / "out/build"
    ctx.work = ctx.out_root / rel_work
    ctx.tree = ctx.work / "tree"
    ctx.logs = ctx.work / "logs"

    kernel_info = json.loads((IPADOS_ROOT / "evidence/ipados27-kernel-build.json").read_text())
    kernel_src = Path(kernel_info["kernel"])
    if not kernel_src.is_file():
        raise SystemExit(f"Missing prelinked kernel: {kernel_src}")
    if sha256_file(kernel_src) != kernel_info["kernel_sha256"]:
        raise SystemExit("Prelinked kernel SHA-256 differs from evidence/ipados27-kernel-build.json")

    bootstrap = inspect_native_bootstrap(ctx, kernel_src)
    syms = set(
        line.split()[-1]
        for line in subprocess.check_output(
            ["llvm-nm", "--defined-only", str(kernel_src)],
            text=True,
            stderr=subprocess.DEVNULL,
        ).splitlines()
        if line.strip()
    )
    for req_sym in (
        "_native_ufs_pad_start_data",
        "_native_ufs_pad_volume",
        "_native_ufs_pad_start_boot_trace",
        "_native_adreno_publish",
        "_native_adreno_accelerator_allocate",
        "_qvanise_boot_watchdog_policy",
        "_PE_builtin_boot_args",
    ):
        if req_sym not in syms:
            raise SystemExit(f"Prelinked kernel missing required symbol: {req_sym}")

    # Copy kernel
    kernel_dst = out_dir / "kernel.macho"
    shutil.copyfile(kernel_src, kernel_dst)

    # Build owner-trust.bundle (Metal plugin + Audio HAL + Wi-Fi supplicant + Bluetooth + launchd cache)
    ipsw_info = json.loads((IPADOS_ROOT / "evidence/ipados27-ipsw-inputs.json").read_text())
    plugin_info = json.loads((IPADOS_ROOT / "out/gpu/linux-native-metal-ios27/plugin-build.json").read_text())
    plugin_cdhash = plugin_info["plugin"]["cdhash"]
    owner_cdhashes = [plugin_cdhash]
    audio_rep = IPADOS_ROOT / "out/audio-hal/report.json"
    if audio_rep.is_file():
        owner_cdhashes.append(json.loads(audio_rep.read_text())["cdhash"])
    wireless_rep = IPADOS_ROOT / "out/wireless-runtime/report.json"
    if wireless_rep.is_file():
        owner_cdhashes.extend(json.loads(wireless_rep.read_text())["cdhashes"].values())
    trust_dst = out_dir / "owner-trust.bundle"
    own_count = build_trust_bundle(ipsw_info, owner_cdhashes, trust_dst)

    # Build gpu-addon.bin (NGPUADD2)
    addon_dst = out_dir / "addon.bin"
    build_gpu_addon(addon_dst)

    # Verify root-policies.bin (from the exact same QvaniseSourceStorage build as RootAnchor.c)
    vroot_src = ctx.tree / "build/qvanise-source-storage/root-policies.bin"
    if not vroot_src.is_file():
        vroot_src = Path(json.loads((IPADOS_ROOT / "evidence/ipados27-root-policies.json").read_text())["root_policies_bin"])
    vroot_hdr = vroot_src.read_bytes()[:32]
    if vroot_hdr[:8] != b"VROOTB01":
        raise SystemExit(f"Invalid VROOTB01 header in {vroot_src}")

    # Build ADT
    adt_dst = out_dir / "kernel.macho.adt"
    low, high, upper_start = build_adt(ctx, args.window_seconds, adt_dst, minimal=args.minimal, resident=args.resident)

    # Build kernel_args (A750 flags & window-seconds live in ADT /defaults; keep < 1000 bytes!)
    if args.minimal:
        kargs = [
            "-v", "serial=3", "cpus=1",
            "native-source-storage=1", "native-ufs-root=1", "data-persist=2",
            "qvanise-desktop-window=1", "qvanise-boot-trace=1",
            "disable-watchdogd=1", "lite=1",
            "timebase-hz=24000000", "vm_compression_limit=524288",
            "kt_fixed_zones=120", "-no_slto_panic",
            *args.extra_arg,
        ]
    else:
        # PE_parse_boot_argn() reads CommandLine + PE_builtin_boot_args (NOT ADT /defaults),
        # so all qvanise-a750-* and qvanise-framebuffer-power MUST stay on CommandLine!
        # Drop qvanise-only fb-gpu/gpu-metal/fb-bgra (caihong uses direct DPU scanout + NativeMetal).
        drop_keys = {
            "qvanise-desktop-window-seconds",
            "gpu-metal",
            "fb-gpu",
            "fb-bgra",
            "vsync-fixed",
            "serial",
            "cpus",
        }
        kargs = [
            a for a in ctx.board["payload"]["kernel_args"]
            if a.split("=", 1)[0] not in drop_keys
        ]
        for add_arg in ("qvanise-framebuffer-power=1", "ca-triple-buffer=1", "no-lc=1", "enable-jobs=com.apple.bluetoothd", *args.extra_arg):
            key = add_arg.split("=", 1)[0]
            if not any(x.split("=", 1)[0] == key for x in kargs):
                kargs.append(add_arg)
    if any("stay-in-macos" in a for a in kargs):
        raise SystemExit("SAFETY ABORT: stay-in-macos in kernel_args!")
    kargs_line = unixnu_payload.check_args(kargs)
    print(f"[stage] kernel_args ({len(kargs_line)} bytes): {kargs_line}", flush=True)

    # Assemble FAT32 stage directory
    boot_fat = out_dir / "boot.fat"
    trace_token = secrets.randbits(64) or 1
    with tempfile.TemporaryDirectory(dir=out_dir, prefix=".stage-") as tmp:
        stage = Path(tmp) / "stage"
        readback = Path(tmp) / "readback"
        payloads = stage / "EFI/UniXNU/Payloads"
        payloads.mkdir(parents=True)
        readback.mkdir()

        shutil.copyfile(kernel_dst, payloads / "kernel.macho")
        shutil.copyfile(adt_dst, payloads / "kernel.macho.adt")
        shutil.copyfile(trust_dst, payloads / "kernel.macho.trustcache")
        shutil.copyfile(addon_dst, payloads / "kernel.macho.gpuaddon")
        shutil.copyfile(vroot_src, payloads / "kernel.macho.vroot")

        unixnu_toml = (
            'version = 1\n'
            '[boot]\n'
            'timeout = 1\n'
            'default = "xnu"\n'
            '[kits]\n'
            'autoload = false\n'
            '[[entry]]\n'
            'id = "xnu"\n'
            f'title = "UniXNU iPadOS 27 {args.version} (16 KiB)"\n'
            'type = "xnu"\n'
            'path = "Payloads/kernel.macho"\n'
            f'args = "{kargs_line}"\n'
            '[[entry]]\n'
            'id = "reset"\n'
            'title = "Restart"\n'
            'type = "action"\n'
            'action = "reset"\n'
            '[[entry]]\n'
            'id = "shutdown"\n'
            'title = "Power off"\n'
            'type = "action"\n'
            'action = "shutdown"\n'
        )
        (stage / "EFI/UniXNU/unixnu.toml").write_text(unixnu_toml)

        for p in [stage, *stage.rglob("*")]:
            os.utime(p, (EPOCH, EPOCH))

        expected = {p.relative_to(stage).as_posix(): sha256_file(p) for p in stage.rglob("*") if p.is_file()}
        write_ufs_fat(stage, boot_fat, "UNIXNUPAD", 1024, trace_token)

        subprocess.run(["mcopy", "-s", "-i", str(boot_fat), "::/EFI", str(readback)], check=True)
        actual = {p.relative_to(readback).as_posix(): sha256_file(p) for p in readback.rglob("*") if p.is_file()}
        if actual != expected:
            raise SystemExit("FAT32 readback verification failed!")

    # Verify PADBTINI marker at 1023 MiB
    trace_off = 1023 << 20
    with boot_fat.open("rb") as f:
        f.seek(trace_off)
        marker = f.read(16)
    if marker != struct.pack("<8sQ", b"PADBTINI", trace_token):
        raise SystemExit("PADBTINI marker mismatch in boot.fat")

    boot_sha = sha256_file(boot_fat)
    manifest = {
        "os_profile": "ipados-27.0.1-24A446",
        "version": args.version,
        "checkpoint": "boot-trace",
        "boot": str(boot_fat),
        "memory_window_bytes": high - upper_start,
        "memory_envelope": [low, high],
        "cpu_count": 8,
        "configured_cpu_count": 8,
        "watchdog_window_seconds": args.window_seconds,
        "stay_in_macos": bool(args.resident),
        "bootstrap": bootstrap,
        "base_kernel_sha256": kernel_info["kernel_sha256"],
        "payload": {
            "kernel_sha256": kernel_info["kernel_sha256"],
            "payload_kernel_sha256": expected["EFI/UniXNU/Payloads/kernel.macho"],
            "adt_sha256": expected["EFI/UniXNU/Payloads/kernel.macho.adt"],
            "trust_cache_sha256": expected["EFI/UniXNU/Payloads/kernel.macho.trustcache"],
            "gpu_addon_sha256": expected["EFI/UniXNU/Payloads/kernel.macho.gpuaddon"],
            "root_policies_sha256": expected["EFI/UniXNU/Payloads/kernel.macho.vroot"],
            "kernel_args": kargs_line,
            "payload_sha256": boot_sha,
            "payload_bytes": boot_fat.stat().st_size,
            "own_trust_entries": own_count,
            "plugin_cdhash": plugin_cdhash,
        },
        "boot_trace": {
            "offset_bytes": trace_off,
            "bytes": 1 << 20,
            "token": f"{trace_token:016x}",
        },
    }
    (out_dir / "payload-build.json").write_text(json.dumps(manifest, indent=2) + "\n")
    shutil.copyfile(IPADOS_ROOT / "evidence/ipados27-kernel-build.json", out_dir / "kernel-build.json")
    print(f"SUCCESS: Staged {boot_fat} (sha256={boot_sha}, token={trace_token:016x}, window={args.window_seconds}s)", flush=True)


if __name__ == "__main__":
    main()
