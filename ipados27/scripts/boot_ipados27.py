#!/usr/bin/env python3
"""Flash iPadOS 27 boot.fat to sda15, arm one-time verified Gunyah-WDT UEFI launch
(launcher-v2.img with auto-restore of stock recovery_a), wait for deterministic
hardware-watchdog auto-return to Android, and read back PADBTR01/PADBTPAN/PADBTFRM trace."""

import argparse
import hashlib
import json
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import time
import uuid

MODEL = "QVANISE"
PAD_ROOT = Path(__file__).resolve().parents[2]
IPADOS_ROOT = PAD_ROOT / "ipados27"
sys.path.insert(0, str(PAD_ROOT / "scripts"))
from pad_adt_identity import bound_adb_serial

SERIAL = bound_adb_serial()
LAUNCHER_IMG = PAD_ROOT / "out/remote-boot/launcher-v2.img"
LAUNCHER_SHA256 = "5f5ee37c4689cb8b9bbf1ccc2ed0c497b6a69817196f799c061313c409e9285e"
REMOTE_BASE = "/data/adb/caihong-remote-boot"
SDA15_BYTES = 1 << 30


def require(cond, msg):
    if not cond:
        raise SystemExit(f"FATAL: {msg}")


def sha256_file(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def root_sh(cmd):
    return 'PATH="$PATH:/debug_ramdisk" su -c ' + shlex.quote("set -e; " + cmd)


def adb_shell(cmd, *, root=False, check=True):
    sc = root_sh(cmd) if root else cmd
    r = subprocess.run(["adb", "-s", SERIAL, "shell", sc], capture_output=True, text=True, check=check)
    return r.stdout.strip()


def wait_for_android(timeout_s=360):
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        r = subprocess.run(["adb", "-s", SERIAL, "get-state"], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip() == "device":
            booted = subprocess.run(
                ["adb", "-s", SERIAL, "shell", "getprop sys.boot_completed"],
                capture_output=True,
                text=True,
            )
            if booted.returncode == 0 and booted.stdout.strip() == "1":
                serial = adb_shell("getprop ro.serialno")
                model = adb_shell("getprop ro.product.model")
                require(serial == SERIAL and model == MODEL, f"unexpected device: {serial}/{model}")
                return True
        time.sleep(3)
    return False


def verify_and_flash_sda15(stage_dir, allow_resident=False):
    manifest = json.loads((stage_dir / "payload-build.json").read_text())
    if not allow_resident:
        require(not manifest.get("stay_in_macos"), "REFUSE to boot stay_in_macos without --resident!")
    boot_fat = Path(manifest["boot"])
    require(boot_fat.is_file() and boot_fat.stat().st_size == SDA15_BYTES, "invalid boot.fat size")
    digest = sha256_file(boot_fat)
    require(digest == manifest["payload"]["payload_sha256"], "boot.fat SHA-256 mismatch")

    # Double-check PADBTINI marker and absence of stay-in-macos
    trace = manifest["boot_trace"]
    with boot_fat.open("rb") as f:
        f.seek(trace["offset_bytes"])
        marker = f.read(16)
    require(marker == struct.pack("<8sQ", b"PADBTINI", int(trace["token"], 16)), "PADBTINI marker mismatch")

    require(wait_for_android(30), f"bound tablet {SERIAL} not ready in Android")
    checks = (
        f'[ "$(getprop ro.serialno)" = {shlex.quote(SERIAL)} ]; '
        f'[ "$(getprop ro.product.model)" = {shlex.quote(MODEL)} ]; '
        '[ "$(readlink -f /dev/block/by-name/unixnu-boot)" = /dev/block/sda15 ]; '
        f'[ "$(blockdev --getsize64 /dev/block/sda15)" = {SDA15_BYTES} ]; '
        '[ "$(cat /sys/class/block/sda15/start)" = 214341632 ]; '
        '[ -z "$(ls /sys/class/block/sda15/holders)" ]; '
    )
    print(f"[flash] Flashing {boot_fat} ({digest[:16]}...) to /dev/block/sda15 on {SERIAL} ...", flush=True)
    cmd = root_sh(checks + "set -o pipefail; gzip -dc | dd of=/dev/block/sda15 bs=4M conv=notrunc,fsync status=none")
    with subprocess.Popen(["gzip", "-1c", str(boot_fat)], stdout=subprocess.PIPE) as enc:
        try:
            subprocess.run(["adb", "-s", SERIAL, "shell", "-T", cmd], stdin=enc.stdout, check=True)
        finally:
            enc.stdout.close()
        require(enc.wait() == 0, "gzip failed")

    actual = adb_shell(checks + "sha256sum /dev/block/sda15", root=True).split()[0]
    require(actual == digest, f"sda15 SHA-256 readback mismatch: {actual} != {digest}")
    print(f"[flash] Verified /dev/block/sda15 readback SHA-256: {actual}", flush=True)
    return manifest


def arm_and_launch_uefi(window_seconds):
    # Ensure any stale armed state is restored first
    adb_shell(f"sh {REMOTE_BASE}/launcher.sh restore", root=True, check=True)

    # Verify on-device launcher-v2.img matches verified Gunyah-WDT carrier
    dev_sha = adb_shell(f"sha256sum {REMOTE_BASE}/launcher-v2.img", root=True).split()[0]
    require(dev_sha == LAUNCHER_SHA256, f"on-device launcher-v2.img SHA-256 mismatch: {dev_sha}")

    stage_name = "upload-" + uuid.uuid4().hex
    stage = f"{REMOTE_BASE}/{stage_name}"
    print(f"[boot] Arming one-time verified Gunyah-WDT UEFI launch (launcher-v2.img, window={window_seconds}s) ...", flush=True)
    adb_shell(
        f"umask 077; mkdir -p {stage}; ln -f {REMOTE_BASE}/launcher-v2.img {stage}/launcher.img; "
        f"sh {REMOTE_BASE}/launcher.sh launch {stage} resident {LAUNCHER_SHA256}",
        root=True,
        check=True,
    )
    print(f"[boot] Triggering one-time reboot,recovery (emmc_dload=0, auto-restore armed) ...", flush=True)
    # reboot command disconnects ADB as the tablet reboots
    subprocess.run(
        ["adb", "-s", SERIAL, "shell", root_sh(f"sh {REMOTE_BASE}/launcher.sh reboot {stage_name}")],
        capture_output=True,
        text=True,
        check=False,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version", help="Version directory under ipados27/out/ (e.g. v001)")
    parser.add_argument("--no-flash", action="store_true", help="Skip flashing sda15")
    parser.add_argument("--resident", action="store_true", help="Allow resident boot (stay in iPadOS 27 without waiting for auto-reboot)")
    parser.add_argument("--wait-timeout", type=int, default=360, help="Seconds to wait for auto-return to Android")
    args = parser.parse_args()

    stage_dir = IPADOS_ROOT / "out" / args.version
    if not args.no_flash:
        manifest = verify_and_flash_sda15(stage_dir, allow_resident=args.resident)
    else:
        manifest = json.loads((stage_dir / "payload-build.json").read_text())
        if not args.resident:
            require(not manifest.get("stay_in_macos"), "REFUSE to boot stay_in_macos without --resident!")
        require(wait_for_android(30), f"bound tablet {SERIAL} not ready in Android")

    t0 = time.monotonic()
    arm_and_launch_uefi(manifest["watchdog_window_seconds"])

    if args.resident:
        print(f"[resident] One-time UEFI launch triggered for {args.version} (qvanise-stay-in-macos=1; 4-layer hardware WDT remains armed for real hangs/panics).", flush=True)
        print("[resident] Tablet is now booting into iPadOS 27 desktop and will stay in iPadOS 27.", flush=True)
        return

    print(f"[wait] Waiting up to {args.wait_timeout}s for hardware watchdog auto-return to Android ...", flush=True)
    time.sleep(25)
    returned = wait_for_android(args.wait_timeout)
    elapsed = time.monotonic() - t0
    if not returned:
        raise SystemExit(
            f"TIMEOUT after {elapsed:.1f}s: {SERIAL} did not return to Android! "
            "Check USB devices (lsusb / fastboot / UEFI debug / Sahara 900E)."
        )

    print(f"[wait] {SERIAL} cleanly auto-returned to Android after {elapsed:.1f}s!", flush=True)
    time.sleep(5)
    restore_log = adb_shell(f"cat {REMOTE_BASE}/restore.log 2>/dev/null || true", root=True, check=False)
    print(f"[wait] Stock recovery_a restore status: {restore_log}", flush=True)

    trace_dir = IPADOS_ROOT / "out" / f"{args.version}-trace"
    trace_dir.mkdir(parents=True, exist_ok=True)
    print(f"[trace] Extracting PADBTR01 / PADBTPAN / PADBTFRM -> {trace_dir} ...", flush=True)
    r_trace = subprocess.run(
        [
            sys.executable,
            str(PAD_ROOT / "scripts/read_pad_boot_trace.py"),
            "--output",
            str(trace_dir),
            "--manifest",
            str(stage_dir / "payload-build.json"),
        ],
        check=False,
    )
    if r_trace.returncode != 0:
        print(f"[trace] read_pad_boot_trace.py exited {r_trace.returncode}; running decode_ipados27_trace.py ...", flush=True)
    if (trace_dir / "boot-trace.bin").is_file():
        subprocess.run(
            [
                sys.executable,
                str(IPADOS_ROOT / "scripts/decode_ipados27_trace.py"),
                str(trace_dir),
                "--manifest",
                str(stage_dir / "payload-build.json"),
            ],
            check=True,
        )
    sys.path.insert(0, str(PAD_ROOT / "scripts"))
    from run_pad_firmware_probe import read_handoff_log
    uefi_log = trace_dir / "qvanise-uefi.log"
    err = read_handoff_log(["adb", "-s", SERIAL], SERIAL, uefi_log)
    print(f"[trace] UEFI handoff log: {uefi_log if not err else 'ERR: ' + str(err)}", flush=True)
    print(f"SUCCESS: Boot trace extracted to {trace_dir}", flush=True)


if __name__ == "__main__":
    main()
