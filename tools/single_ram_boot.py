#!/usr/bin/env python3
"""Single-shot pure-RAM boot helper for nubia Pad Pro (NT01 / PQ83P02).

Only ever runs `fastboot boot <image>` once: it never flashes, erases or
modifies any partition.  Works on Windows, Linux and macOS with Python 3.8+
and platform-tools (adb + fastboot) on PATH or passed with --tools-dir.

Examples:
  python3 tools/single_ram_boot.py --image boot-t16b-next-full-v9c-ignoredst.img
  python3 tools/single_ram_boot.py --image boot-v10a.img --serial <REDACTED>
  python3 tools/single_ram_boot.py --image boot-v10a.img --reboot-from macos \
      --ssh-host <DEVICE_IP> --ssh-user <USER> --ssh-password-env NT01_SSH_PASSWORD
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

BOOT_PART_BYTES = 0x6000000  # 96 MiB


def which_tool(name: str, tools_dir: str | None) -> str:
    if tools_dir:
        for cand in (Path(tools_dir) / (name + ".exe"), Path(tools_dir) / name):
            if cand.is_file():
                return str(cand)
    found = shutil.which(name)
    if found:
        return found
    raise SystemExit(f"{name} not found; install Android platform-tools or pass --tools-dir")


def run(cmd, timeout=30, input_text=None):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, input=input_text)
        return r.returncode, (r.stdout or ""), (r.stderr or "")
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT"


def fastboot_devices(fb: str):
    rc, out, _ = run([fb, "devices"], 15)
    if rc != 0:
        return []
    devs = []
    for line in out.splitlines():
        parts = line.split()
        if parts and "fastboot" in line:
            devs.append(parts[0])
    return devs


def adb_device(adb: str, serial: str | None):
    rc, out, _ = run([adb, "devices"], 15)
    if rc != 0:
        return None
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            if serial is None or parts[0] == serial:
                return parts[0]
    return None


def wait_for(pred, timeout: float, step: float = 2.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        value = pred()
        if value:
            return value
        time.sleep(step)
    return None


def reboot_from_macos(host: str, user: str, port: int, password_env: str, timeout: float) -> None:
    password = os.environ.get(password_env, "")
    if not password:
        raise SystemExit(
            f"--reboot-from macos needs the password in ${password_env}; "
            "or reboot the tablet to HyperOS manually and run this script again"
        )
    try:
        import paramiko  # type: ignore
    except Exception:
        raise SystemExit("pip install paramiko  (or reboot to HyperOS manually)")
    client = paramiko.SSHClient()
    client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    client.connect(host, port=port, username=user, password=password, timeout=10,
                   auth_timeout=10, banner_timeout=10, allow_agent=False, look_for_keys=False)
    client.exec_command("shutdown -r now", timeout=10)
    client.close()
    print(f"[ram-boot] reboot requested on {user}@{host}, waiting for adb ...", flush=True)
    if not wait_for(lambda: adb_available(timeout=5), timeout):
        raise SystemExit("tablet did not come back to HyperOS/adb in time")


def adb_available(timeout=5):
    adb = os.environ.get("_RAMBOOT_ADB") or shutil.which("adb")
    if not adb:
        return None
    return adb_device(adb, os.environ.get("_RAMBOOT_SERIAL"))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--image", required=True, help="boot image to fastboot boot (96 MiB AVB image)")
    ap.add_argument("--serial", default=None, help="device serial shown by `fastboot devices`")
    ap.add_argument("--tools-dir", default=None, help="directory containing adb and fastboot")
    ap.add_argument("--sha256", default=None, help="expected sha256 of the image (optional guard)")
    ap.add_argument("--reboot-from", choices=["none", "auto", "adb", "macos"], default="auto",
                    help="how to get into bootloader if not already in fastboot (default: auto = adb if visible)")
    ap.add_argument("--ssh-host", default=None, help="macOS desktop IP/host for --reboot-from macos")
    ap.add_argument("--ssh-user", default="<USER>", help="macOS account on the tablet (set your own)")
    ap.add_argument("--ssh-port", type=int, default=22)
    ap.add_argument("--ssh-password-env", default="NT01_SSH_PASSWORD")
    ap.add_argument("--reboot-timeout", type=float, default=120.0)
    ap.add_argument("--boot-wait", type=float, default=45.0, help="seconds to wait after fastboot boot before returning")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()

    img = Path(a.image)
    if not img.is_file():
        raise SystemExit(f"image not found: {img}")
    size = img.stat().st_size
    if size != BOOT_PART_BYTES:
        print(f"[ram-boot] warning: image is {size} bytes, expected {BOOT_PART_BYTES} (96 MiB boot partition)", flush=True)
    digest = hashlib.sha256(img.read_bytes()).hexdigest()
    print(f"[ram-boot] image={img.name} size={size} sha256={digest}", flush=True)
    if a.sha256 and digest.lower() != a.sha256.lower():
        raise SystemExit("image sha256 does not match --sha256")

    adb = which_tool("adb", a.tools_dir)
    fb = which_tool("fastboot", a.tools_dir)
    os.environ["_RAMBOOT_ADB"] = adb
    os.environ["_RAMBOOT_SERIAL"] = a.serial or ""

    devs = fastboot_devices(fb)
    if not devs:
        mode = a.reboot_from
        if mode == "macos":
            if not a.ssh_host:
                raise SystemExit("--reboot-from macos requires --ssh-host")
            reboot_from_macos(a.ssh_host, a.ssh_user, a.ssh_port, a.ssh_password_env, a.reboot_timeout)
            adb_dev = None
        else:
            adb_dev = adb_device(adb, a.serial)
        if not fastboot_devices(fb):
            if a.reboot_from == "macos" or adb_dev is None:
                adb_dev = adb_device(adb, a.serial)
            if adb_dev is None:
                raise SystemExit(
                    "no fastboot or adb device found. Reboot the tablet into bootloader "
                    "(from HyperOS: `adb reboot bootloader`; or power off, hold Vol-Down + Power) and retry."
                )
            print(f"[ram-boot] adb device {adb_dev}: rebooting to bootloader ...", flush=True)
            run([adb, "-s", adb_dev, "reboot", "bootloader"], 15)
            if not wait_for(lambda: fastboot_devices(fb), a.reboot_timeout):
                raise SystemExit("device did not enter fastboot mode in time")
        devs = fastboot_devices(fb)

    serial = a.serial or devs[0]
    if a.serial and serial not in devs:
        raise SystemExit(f"fastboot serial {a.serial} not found (devices: {', '.join(devs)})")
    cmd = [fb, "-s", serial, "boot", str(img)]
    print(f"[ram-boot] $ {' '.join(cmd)}", flush=True)
    if a.dry_run:
        return 0
    rc, out, err = run(cmd, timeout=180)
    if out.strip():
        print(out.strip())
    if err.strip():
        print(err.strip(), file=sys.stderr)
    if rc != 0:
        raise SystemExit(f"fastboot boot failed rc={rc}")
    print(f"[ram-boot] fastboot boot accepted; waiting {a.boot_wait:.0f}s for kernel/userspace ...", flush=True)
    time.sleep(a.boot_wait)
    print("[ram-boot] done (single RAM boot; nothing was flashed).", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
