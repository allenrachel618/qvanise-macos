#!/usr/bin/env python3
"""Build libNt01Bt.a (NT01 WCN7850 Bluetooth kernel objects) on macOS.

This is the reproducible version of the bring-up script.  It compiles the
vendored sources in drivers/QcaBluetooth (qbt core/linux/tty + Linux btqca +
board driver) against the XNU compile records that a UniXNU bootstrap kernel
pass leaves in build/xnu/ios-obj, using the iPhoneOS SDK from Xcode.
Only two small WCN7850 firmware blobs are downloaded (pinned sha256).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import urllib.request
from pathlib import Path

FW_BASE = "https://raw.githubusercontent.com/ianchb/sheng-firmware/053da477a5c338ac28d7c1c869e8c3ff7ca24d11/qca/"
FW_PINS = {
    "hmtbtfw20.tlv": (231484, "e757354efe4af4260b47ca98da9023e8d90120f3652e836dfb2b72c5d9fb2720"),
    "hmtnv20.bin": (9036, "8c54ce84da45b71d8d5ec4063cd3d508a4083e0dd0dfb9e11fb7baed383a51e4"),
}


def run(cmd, **kw):
    cmd = [str(x) for x in cmd]
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        raise SystemExit(
            "command failed: " + " ".join(cmd)[:400] + "\n" + (r.stdout or "")[-3000:] + "\n" + (r.stderr or "")[-3000:]
        )
    return r.stdout


def fetch_firmware(cache: Path) -> dict:
    cache.mkdir(parents=True, exist_ok=True)
    out = {}
    for name, (size, sha) in FW_PINS.items():
        path = cache / name
        if not path.is_file() or path.stat().st_size != size or hashlib.sha256(path.read_bytes()).hexdigest() != sha:
            data = None
            last = None
            for _ in range(3):
                try:
                    with urllib.request.urlopen(FW_BASE + name, timeout=60) as resp:
                        data = resp.read()
                    break
                except Exception as exc:  # retry transient network failures
                    last = exc
            if data is None:
                raise SystemExit(f"cannot download {name}: {last}")
            if len(data) != size or hashlib.sha256(data).hexdigest() != sha:
                raise SystemExit(f"firmware mismatch for {name}")
            path.write_bytes(data)
        out[name] = path.read_bytes()
    return out


def write_fw_header(fw: dict, dst: Path) -> None:
    lines = ["#pragma once\n#include <stdint.h>\n"]
    for var, name in (("kNtBtTlv", "hmtbtfw20.tlv"), ("kNtBtNv", "hmtnv20.bin")):
        b = fw[name]
        rows = [",".join(f"0x{x:02x}" for x in b[i:i + 32]) for i in range(0, len(b), 32)]
        lines.append(
            f'__attribute__((section("__DATA,__data"))) static uint8_t {var}[{len(b)}] = {{\n'
            + ",\n".join(rows)
            + "\n};\n"
        )
    dst.write_text("\n".join(lines), encoding="utf-8")


def compile_unit(rec, src: Path, dst: Path, extra, tree: Path, sdkroot: str) -> None:
    cmd, args, idx = [], rec["arguments"], 0
    while idx < len(args):
        val = args[idx]
        if val == rec["file"]:
            cmd.append(str(src))
        elif val == "-o":
            cmd += ["-o", str(dst)]
            idx += 1
        elif val in ("-MF", "-MT", "-MJ"):
            idx += 1
        elif val == "-Xclang" and idx + 1 < len(args) and args[idx + 1].startswith("-W"):
            idx += 1
        elif not val.startswith("-W"):
            cmd.append(val)
        idx += 1
    cmd += [
        "-Os", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-I", str(tree / ".cache/xnu-work/osfmk"), *extra,
    ]
    r = subprocess.run(cmd, cwd=rec["directory"], capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(
            f"compile failed: {src.name}\n{r.stderr[-6000:] or r.stdout[-3000:]}"
        )
    data = dst.read_bytes()
    if data[:4] != bytes.fromhex("cffaedfe") or data[4:8] != b"\x0c\x00\x00\x01":
        raise SystemExit(f"not an arm64e Mach-O object: {dst}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--unixnu-tree", required=True, help="UniXNU out/.../tree directory (build products + compile records)")
    ap.add_argument("--device", required=True, help="device repository root")
    ap.add_argument("--out", required=True, help="output directory")
    ap.add_argument("--sdkroot", default=os.environ.get("SDKROOT", ""))
    a = ap.parse_args()

    tree = Path(a.unixnu_tree).resolve()
    dev = Path(a.device).resolve()
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    sdk = a.sdkroot or run(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"]).strip()

    qca = dev / "drivers/QcaBluetooth"
    qbt = qca / "qbt"
    inc = out / "inc"
    inc.mkdir(exist_ok=True)

    fw = fetch_firmware(out / "firmware")
    write_fw_header(fw, inc / "Nt01BtFwBlob.h")
    for name in ("Nt01BtStockTable.inc", "PadBluetoothHci.h", "PadBluetoothHciShim.inc", "PadQupSerialVote.h"):
        (inc / name).write_bytes((qca / "inc" / name).read_bytes())

    cbsd = json.loads("[" + (tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/kern_exec.o.json").read_text().strip().rstrip(",") + "]")[0]
    cpp_rec = json.loads((tree / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json").read_text().strip().rstrip(","))

    inc_flags = [
        "-I", str(inc), "-I", str(qbt / "include"), "-I", str(qbt / "src"), "-I", str(qbt / "shim"),
        "-I", str(qca / "linux"), "-I", str(dev / "package"),
    ]
    common_tail = ["-Wno-error", "-Wno-sign-compare", "-mgeneral-regs-only", "-isysroot", sdk]

    objs = []
    c_items = [
        (qbt / "src/qbt_core.c", "qbt_core.o"),
        (qbt / "src/qbt_linux.c", "qbt_linux.o"),
        (qca / "qbt_tty_board.c", "qbt_tty.o"),
        (qca / "linux/btqca.c", "btqca.o"),
    ]
    for src, oname in c_items:
        dst = out / oname
        compile_unit(cbsd, src, dst, common_tail + inc_flags, tree, sdk)
        objs.append(dst)

    cpp_extra = [
        "-Wno-unknown-warning-option", "-Wno-unnecessary-virtual-specifier", "-Wno-c99-designator",
        "-Wno-reorder-init-list", "-Wno-deprecated-enum-enum-conversion",
    ]
    cpp_items = [
        (qca / "Nt01BtDriver.cpp", "Nt01BtDriver.o"),
        (dev / "package/PadQupSerialVote.cpp", "PadQupSerialVote.o"),
    ]
    for src, oname in cpp_items:
        dst = out / oname
        compile_unit(cpp_rec, src, dst, cpp_extra + common_tail + inc_flags, tree, sdk)
        objs.append(dst)

    lib = out / "libNt01Bt.a"
    if lib.exists():
        lib.unlink()
    run(["xcrun", "ar", "rcs", lib, *objs])
    run(["xcrun", "ranlib", lib])
    sha = hashlib.sha256(lib.read_bytes()).hexdigest()
    print(f"BT_LIB {lib} sha256={sha} size={lib.stat().st_size}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
