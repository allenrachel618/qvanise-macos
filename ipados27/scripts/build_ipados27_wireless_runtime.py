#!/usr/bin/env python3
"""Cross-compile and stage iPadOS 27 (24A446) Wi-Fi 7, Bluetooth 5.4, IRIS33 VPU firmware, and merged launchd cache on Linux."""
import contextlib
import hashlib
import importlib.util
import json
import os
import plistlib
import runpy
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

IPADOS_ROOT = Path(__file__).resolve().parents[1]
PAD_ROOT = IPADOS_ROOT.parent
QVANISE = PAD_ROOT / "sources/UniXNU-qvanise"
WIFI_COMP = QVANISE / "drivers/Ath12kWifi"
BT_COMP = QVANISE / "drivers/QcaBluetooth"
OS_DMG = IPADOS_ROOT / ".cache/ipsw/24A446/043-68950-668.dmg"
OUT = IPADOS_ROOT / "out/wireless-runtime"
LDID16K = PAD_ROOT / ".cache/runtime-tools/ldid16k"

sys.path.insert(0, str(IPADOS_ROOT / "scripts"))
sys.path.insert(0, str(PAD_ROOT / "scripts"))
from build_ipados27_native_metal import ensure_ios27_sdk, WORK


def verify_ios_macho_sig(binary: Path, expected_ident: str) -> dict:
    """Verify an arm64e iOS Mach-O (executable or dylib) LC_BUILD_VERSION & SHA-256 CodeDirectory."""
    data = binary.read_bytes()
    magic, cpu, sub, kind, count = struct.unpack_from("<5I", data, 0)
    if (magic, cpu) != (0xFEEDFACF, 0x100000C) or sub not in (0x80000002, 0x81000002) or kind not in (2, 6, 8):
        raise ValueError(f"Unexpected arm64e Mach-O header for {binary.name}: {(hex(magic), hex(cpu), hex(sub), kind)}")
    at = 32
    sig_off = sig_len = 0
    platform = 0
    for _ in range(count):
        cmd, size = struct.unpack_from("<2I", data, at)
        if cmd == 0x32:  # LC_BUILD_VERSION
            platform = struct.unpack_from("<I", data, at + 8)[0]
        elif cmd == 0x1D:  # LC_CODE_SIGNATURE
            sig_off, sig_len = struct.unpack_from("<2I", data, at + 8)
        at += size
    if platform != 2:
        raise ValueError(f"Expected PLATFORM_IOS (2) in {binary.name}, got {platform}")
    if not sig_off or not sig_len:
        raise ValueError(f"Missing LC_CODE_SIGNATURE in {binary.name}")
    packed = data[sig_off : sig_off + sig_len]
    smagic, send, entries = struct.unpack_from(">3I", packed, 0)
    if smagic != 0xFADE0CC0 or send > len(packed):
        raise ValueError(f"Invalid SuperBlob in {binary.name}")
    cd = None
    for slot, pos in struct.iter_unpack(">2I", packed[12 : 12 + 8 * entries]):
        limit = pos + struct.unpack_from(">I", packed, pos + 4)[0]
        if slot == 0:
            cd = packed[pos:limit]
            break
    if not cd:
        raise ValueError(f"Missing CodeDirectory in {binary.name}")
    cmagic, csize, _, flags, hashes, ident, _, pages, limit = struct.unpack_from(">9I", cd, 0)
    name = cd[ident : cd.index(b"\0", ident)].decode()
    page_shift = cd[39]
    page_size = 1 << page_shift
    if (cmagic, csize, limit, name) != (0xFADE0C02, len(cd), sig_off, expected_ident) or not (flags & 2):
        raise ValueError(f"Unexpected CodeDirectory for {binary.name} ({name})")
    for i in range(pages):
        start = hashes + 32 * i
        if cd[start : start + 32] != hashlib.sha256(data[i * page_size : min((i + 1) * page_size, limit)]).digest():
            raise ValueError(f"Code page {i} hash mismatch in {binary.name}")
    return dict(
        cdhash=hashlib.sha256(cd).hexdigest()[:40],
        sha256=hashlib.sha256(data).hexdigest(),
        bytes=len(data),
        page_size=page_size,
    )


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


@contextlib.contextmanager
def mounted_apfs_ro(image: Path, point: Path):
    point.mkdir(parents=True, exist_ok=True)
    subprocess.run(["mount", "-t", "apfs", "-o", "ro,loop", str(image), str(point)], check=True)
    try:
        yield point
    finally:
        subprocess.run(["umount", str(point)], check=True)


def extract_embedded_entitlements(macho_path: Path) -> tuple[str, bytes]:
    """Read identifier and raw XML entitlements from an existing Mach-O LC_CODE_SIGNATURE."""
    data = macho_path.read_bytes()
    magic, _, _, _, ncmds = struct.unpack_from("<5I", data, 0)
    assert magic == 0xFEEDFACF
    off = 32
    sig_off = sig_len = 0
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<2I", data, off)
        if cmd == 0x1D:
            sig_off, sig_len = struct.unpack_from("<2I", data, off + 8)
            break
        off += cmdsize
    assert sig_off and sig_len
    sb = data[sig_off : sig_off + sig_len]
    smagic, slen, count = struct.unpack_from(">3I", sb, 0)
    assert smagic == 0xFADE0CC0 and slen <= len(sb)
    ident = ""
    ent_xml = b""
    for i in range(count):
        slot, boff = struct.unpack_from(">2I", sb, 12 + 8 * i)
        bmagic, blen = struct.unpack_from(">2I", sb, boff)
        if slot == 0 and bmagic == 0xFADE0C02:
            ident_off = struct.unpack_from(">I", sb, boff + 20)[0]
            ident = sb[boff + ident_off : sb.index(b"\0", boff + ident_off)].decode()
        elif slot == 5 and bmagic == 0xFADE7171:
            ent_xml = sb[boff + 8 : boff + blen]
    assert ident and ent_xml
    return ident, ent_xml


def build_detached_codesig(target_path: Path, identifier: str, sig_path: Path, page_shift: int = 12) -> str:
    """Create a standard Apple detached SuperBlob (0xfade0cc0) + SHA-256 CodeDirectory (0xfade0c02) for a data file."""
    data = target_path.read_bytes()
    page_size = 1 << page_shift
    n_code_slots = (len(data) + page_size - 1) // page_size
    ident_bytes = identifier.encode("utf-8") + b"\0"

    # CodeDirectory version 0x20400 header is 88 bytes (22 x uint32/fields)
    # Fields: magic, length, version, flags, hashOffset, identOffset, nSpecialSlots, nCodeSlots,
    #         codeLimit, hashSize(1), hashType(1), platform(1), pageSize(1), spare2(4),
    #         scatterOffset(4), teamOffset(4), spare3(4), codeLimit64(8), execSegBase(8), execSegLimit(8), execSegFlags(8)
    hdr_size = 88
    ident_offset = hdr_size
    hash_offset = ident_offset + len(ident_bytes)
    hashes = b"".join(
        hashlib.sha256(data[i * page_size : min((i + 1) * page_size, len(data))]).digest()
        for i in range(n_code_slots)
    )
    cd_len = hash_offset + len(hashes)
    cd_hdr = struct.pack(
        ">9I4B4I4Q",
        0xFADE0C02,     # magic
        cd_len,         # length
        0x20400,        # version
        0x00000002,     # flags: CS_ADHOC
        hash_offset,    # hashOffset
        ident_offset,   # identOffset
        0,              # nSpecialSlots
        n_code_slots,   # nCodeSlots
        len(data),      # codeLimit
        32,             # hashSize (SHA-256)
        2,              # hashType (CS_HASHTYPE_SHA256)
        0,              # platform
        page_shift,     # pageSize (log2 = 12 -> 4096)
        0,              # spare2
        0,              # scatterOffset
        0,              # teamOffset
        0,              # spare3
        0,              # codeLimit64
        0,              # execSegBase
        0,              # execSegLimit
        0,              # execSegFlags
    )
    assert len(cd_hdr) == hdr_size
    cd_blob = cd_hdr + ident_bytes + hashes
    assert len(cd_blob) == cd_len

    req_blob = struct.pack(">3I", 0xFADE0C01, 12, 0)
    cms_blob = struct.pack(">2I", 0xFADE0B01, 8)

    # SuperBlob with 3 entries: slot 0 (CD), slot 2 (Requirements), slot 0x10000 (CMS)
    sb_hdr_size = 12 + 3 * 8
    off0 = sb_hdr_size
    off1 = off0 + len(cd_blob)
    off2 = off1 + len(req_blob)
    total = off2 + len(cms_blob)
    sb = (
        struct.pack(">3I", 0xFADE0CC0, total, 3)
        + struct.pack(">2I", 0, off0)
        + struct.pack(">2I", 2, off1)
        + struct.pack(">2I", 0x10000, off2)
        + cd_blob
        + req_blob
        + cms_blob
    )
    assert len(sb) == total
    sig_path.write_bytes(sb)
    return hashlib.sha256(cd_blob).hexdigest()[:40]


def verify_ios_deps(binary: Path, llvm_bin: Path, env: dict) -> None:
    out = subprocess.check_output([str(llvm_bin / "llvm-otool"), "-L", str(binary)], env=env, text=True)
    for line in out.splitlines()[1:]:
        dep = line.strip().split(" ", 1)[0]
        if "/Versions/" in dep and "IOKit" not in dep:
            raise SystemExit(f"Non-iOS framework path in {binary.name}: {dep}")


def main() -> None:
    sdk_ios = ensure_ios27_sdk()
    if OUT.exists():
        shutil.rmtree(OUT)
    OUT.mkdir(parents=True)

    llvm = WORK / "llvm-apt/sysroot/usr"
    llvm_bin = llvm / "lib/llvm-24/bin"
    bindir = WORK / "bin"
    clang = bindir / "clang"
    env = dict(
        os.environ,
        PATH=f"{bindir}:{os.environ['PATH']}",
        PAD_METAL_SDK=str(sdk_ios),
        PAD_METAL_BIN=str(bindir),
        PAD_METAL_LLVM=str(llvm_bin),
        LD_LIBRARY_PATH=f"{llvm}/lib/x86_64-linux-gnu:{llvm}/lib/llvm-24/lib",
    )

    cdhashes = {}

    # ------------------------------------------------------------------
    # 1. Wi-Fi 7: cross-compile unixnu-wpa_supplicant (arm64e-apple-ios27.0)
    # ------------------------------------------------------------------
    print("[1/5] Building arm64e-apple-ios27.0 unixnu-wpa_supplicant...", flush=True)
    subprocess.run([sys.executable, str(WIFI_COMP / "tools/prepare-supplicant.py")], check=True)
    wpa_build = OUT / "wpa-ios-build"
    wpa_build.mkdir(parents=True)
    wpa_stub_inc = OUT / "wpa-stub-inc"
    (wpa_stub_inc / "CoreServices").mkdir(parents=True)
    (wpa_stub_inc / "CoreServices/CoreServices.h").write_text("/* iOS SDK CoreServices stub for os_unix.c */\n")
    wpa_src_dir = WIFI_COMP / "out/wpa-src/wpa_supplicant"
    wpa_flags = [
        "-O2", "-g0", "-Wall", "-MMD", "-Werror=implicit-function-declaration",
        f"-I{wpa_stub_inc}",
        f"-I{WIFI_COMP / 'include'}",
        f"-I{WIFI_COMP / 'userspace'}",
        f"-I{wpa_src_dir}",
        "-target", "arm64e-apple-ios27.0",
        "-isysroot", str(sdk_ios),
    ]
    wpa_link = ["-target", "arm64e-apple-ios27.0", "-isysroot", str(sdk_ios)]
    (wpa_src_dir / "wpa_supplicant").unlink(missing_ok=True)
    wpa_log = OUT / "wpa-ios.log"
    with wpa_log.open("w") as lf:
        subprocess.run(
            [
                "make", "-j8", "wpa_supplicant", "V=1",
                f"CC={clang}",
                f"BUILDDIR={wpa_build}",
                f"EXTRA_CFLAGS={shlex.join(wpa_flags)}",
                f"LDFLAGS={shlex.join(wpa_link)}",
            ],
            cwd=wpa_src_dir,
            env=env,
            stdout=lf,
            stderr=subprocess.STDOUT,
            check=True,
        )
    wifi_bin_dir = OUT / "wifi-bin"
    wifi_bin_dir.mkdir(parents=True)
    supplicant = wifi_bin_dir / "unixnu-wpa_supplicant"
    shutil.copy2(wpa_src_dir / "wpa_supplicant", supplicant)
    supplicant.chmod(0o755)
    subprocess.run([str(llvm_bin / "llvm-strip"), "-x", str(supplicant)], env=env, check=True)
    sup_ent = OUT / "supplicant-entitlements.plist"
    sup_ent.write_bytes(plistlib.dumps({"com.apple.private.security.no-container": True}))
    subprocess.run(
        [str(LDID16K), f"-S{sup_ent}", "-Hsha256", "-Iorg.unixnu.wifi.supplicant", str(supplicant)],
        check=True,
    )
    verify_ios_deps(supplicant, llvm_bin, env)
    sup_sig = verify_ios_macho_sig(supplicant, "org.unixnu.wifi.supplicant")
    cdhashes["wifi-bin/unixnu-wpa_supplicant"] = sup_sig["cdhash"]
    print(f"  unixnu-wpa_supplicant cdhash={sup_sig['cdhash']} bytes={supplicant.stat().st_size}", flush=True)

    etc_wifi = OUT / "etc/wifi"
    etc_wifi.mkdir(parents=True)
    (etc_wifi / "wpa_supplicant.conf").write_text("# Networks arrive from the native Wi-Fi control channel.\nap_scan=1\n")

    # Stage verified WCN7850 stock firmware blobs from existing caihong stock-runtime addon
    print("[2/5] Staging WCN7850 Wi-Fi 7 stock firmware...", flush=True)
    codec = runpy.run_path(str(PAD_ROOT / "sources/UniXNU/scripts/addon-add-dir.py"))
    stock_entries = dict(
        (name, body) for name, _, body in codec["read"](PAD_ROOT / "out/wifi-wcn7850/stock-runtime/addon.bin")
    )
    fw_wifi_dir = OUT / "firmware/ath12k/WCN7850/hw2.0"
    fw_wifi_dir.mkdir(parents=True)
    expected_wifi_fw = {
        "amss.bin": "4d8b34c21ceef08924989b07227a73e345befcae871f876e492a5676481ecdbf",
        "m3.bin": "0e72f44df7defc269fe92dcea25d4d409046c04b77d41c510c52879b3dfc1055",
        "board.bin": "234d4007e2f8d77fc102c4ddbfb779bd1e980704848e6af033a174bff3f0f9bc",
        "regdb.bin": "b16bf3cd845604f74054c929ad75bd6e204f08396991097716f1145498315362",
        "Notice.txt": "515bf4c9d620a87458e4447fe01a0e9bc384d1c3e0037cc4c3d2037b1ff25525",
    }
    for name, want_sha in expected_wifi_fw.items():
        key = f"firmware/ath12k/WCN7850/hw2.0/{name}"
        body = stock_entries[key]
        if sha256_bytes(body) != want_sha:
            raise SystemExit(f"WCN7850 firmware SHA-256 mismatch for {name}")
        (fw_wifi_dir / name).write_bytes(body)
    (fw_wifi_dir / "join.txt").write_bytes(b"\n\n")

    # ------------------------------------------------------------------
    # 2. Bluetooth 5.4: BlueTool + QcaBTType0.dylib + patched 24A446 bluetoothd
    # ------------------------------------------------------------------
    print("[3/5] Building arm64e-apple-ios27.0 Bluetooth userland (BlueTool, QcaBTType0.dylib, bluetoothd)...", flush=True)
    bt_bin_dir = OUT / "bluetooth-bin"
    bt_lib_dir = OUT / "bluetooth-lib"
    bt_tmp = OUT / "bt-build"
    for d in (bt_bin_dir, bt_lib_dir, bt_tmp):
        d.mkdir(parents=True)

    # Load native_ios27 module from QcaBluetooth/tools
    sys.path.insert(0, str(BT_COMP / "tools"))
    import native_ios27

    # 2a. BlueTool
    bluetool = bt_bin_dir / "BlueTool"
    subprocess.run(
        [
            str(clang), "-target", "arm64e-apple-ios27.0", "-isysroot", str(sdk_ios),
            "-O2", "-Wall", "-Wextra", "-Werror", "-fblocks", "-fstack-protector-strong",
            str(BT_COMP / "userland/BlueTool.c"), "-o", str(bluetool),
        ],
        env=env,
        check=True,
    )
    bluetool.chmod(0o755)
    bt_ent = bt_tmp / "BlueTool.entitlements.plist"
    bt_ent.write_bytes(plistlib.dumps({"com.apple.private.security.no-container": True}))
    subprocess.run(
        [str(LDID16K), f"-S{bt_ent}", "-Hsha256", "-Iorg.unixnu.bluetooth.BlueTool", str(bluetool)],
        check=True,
    )
    verify_ios_deps(bluetool, llvm_bin, env)
    bt_sig = verify_ios_macho_sig(bluetool, "org.unixnu.bluetooth.BlueTool")
    cdhashes["bluetooth-bin/BlueTool"] = bt_sig["cdhash"]
    print(f"  BlueTool cdhash={bt_sig['cdhash']} bytes={bluetool.stat().st_size}", flush=True)

    # 2b. QcaBTType0.dylib
    (bt_tmp / "qbt_ios27_layout.h").write_text(native_ios27.layout_header())
    type0 = bt_lib_dir / "QcaBTType0.dylib"
    subprocess.run(
        [
            str(clang), "-target", "arm64e-apple-ios27.0", "-isysroot", str(sdk_ios),
            "-dynamiclib", "-install_name", "/usr/lib/QcaBTType0.dylib",
            "-O2", "-Wall", "-Wextra", "-Werror", "-fvisibility=hidden", "-fstack-protector-strong",
            "-I", str(bt_tmp),
            str(BT_COMP / "userland/Type0.c"), "-o", str(type0),
        ],
        env=env,
        check=True,
    )
    type0.chmod(0o755)
    subprocess.run(
        [str(LDID16K), "-S", "-Hsha256", "-Iorg.unixnu.bluetooth.Type0", str(type0)],
        check=True,
    )
    verify_ios_deps(type0, llvm_bin, env)
    t0_sig = verify_ios_macho_sig(type0, "org.unixnu.bluetooth.Type0")
    t0_cdhash = t0_sig["cdhash"]
    cdhashes["bluetooth-lib/QcaBTType0.dylib"] = t0_cdhash
    print(f"  QcaBTType0.dylib cdhash={t0_cdhash} bytes={type0.stat().st_size}", flush=True)

    # 2c. Extract 24A446 bluetoothd & launchd.plist from OS DMG, patch bluetoothd, merge launchd.plist
    xpc_dir = OUT / "xpc"
    xpc_dir.mkdir(parents=True)
    with tempfile.TemporaryDirectory(prefix="os24a446-") as td:
        with mounted_apfs_ro(OS_DMG, Path(td) / "os") as os_mnt:
            orig_btd = os_mnt / "usr/sbin/bluetoothd"
            orig_btd_copy = bt_tmp / "bluetoothd.orig"
            shutil.copyfile(orig_btd, orig_btd_copy)
            btd_ident, btd_ent_xml = extract_embedded_entitlements(orig_btd_copy)
            img = native_ios27.NativeImage(orig_btd_copy)
            patched = img.vendor_routing().volatile_root_keys().h4_shutdown().capability_adapter()
            btd = bt_bin_dir / "bluetoothd"
            btd.write_bytes(patched.data)
            btd.chmod(0o755)
            btd_ent = bt_tmp / "bluetoothd.entitlements.plist"
            btd_ent.write_bytes(btd_ent_xml)
            subprocess.run(
                [str(LDID16K), f"-S{btd_ent}", "-Hsha256", f"-I{btd_ident}", str(btd)],
                check=True,
            )
            btd_sig = verify_ios_macho_sig(btd, btd_ident)
            final_btd = native_ios27._inspect.Image(btd)
            assert final_btd.uuid == native_ios27.ORIGINAL_UUID and final_btd.subtype == 0x80000002
            assert final_btd.data.count(native_ios27.NATIVE_DYLIB + b"\0") == 1
            cdhashes["bluetooth-bin/bluetoothd"] = btd_sig["cdhash"]
            print(f"  bluetoothd ({btd_ident}) cdhash={btd_sig['cdhash']} bytes={btd.stat().st_size}", flush=True)

            # Marker file checked by XNU bluetooth-bin mount
            marker = {
                "native_input_sha256": native_ios27.ORIGINAL_SHA256,
                "files": {
                    "bin/BlueTool": sha256_bytes(bluetool.read_bytes()),
                    "bin/bluetoothd": sha256_bytes(btd.read_bytes()),
                    "lib/QcaBTType0.dylib": sha256_bytes(type0.read_bytes()),
                },
            }
            (bt_bin_dir / "QcaBluetooth.runtime").write_text(json.dumps(marker, sort_keys=True) + "\n")

            # Merge launchd.plist (Wi-Fi supplicant job + BlueTool override + iconservicesagent SW env)
            print("[4/5] Merging and detached-signing iPadOS 27 xpc/launchd.plist...", flush=True)
            orig_lp = (os_mnt / "System/Library/xpc/launchd.plist").read_bytes()
            merged = plistlib.loads(orig_lp)
            jobs = merged["LaunchDaemons"]
            sup_key = "/System/Library/LaunchDaemons/org.unixnu.wifi.supplicant.plist"
            assert sup_key not in jobs
            jobs[sup_key] = {
                "Label": "org.unixnu.wifi.supplicant",
                "ProgramArguments": [
                    "/usr/libexec/unixnu-wpa_supplicant", "-Dqvanise", "-ien0",
                    "-c/private/var/ngpu/etc/wifi/wpa_supplicant.conf", "-q", "-s",
                ],
                "RunAtLoad": True,
                "KeepAlive": True,
                "ThrottleInterval": 3,
                "UserName": "root",
                "Umask": 0o77,
                "ProcessType": "Interactive",
            }
            bt_matches = [j for j in jobs.values() if j.get("Label") == "com.apple.BlueTool"]
            assert len(bt_matches) == 1
            bt_matches[0].update({
                "UserName": "root",
                "EnableTransactions": True,
                "EnablePressuredExit": False,
                "ThrottleInterval": 3,
            })
            lp_path = xpc_dir / "launchd.plist"
            lp_bytes = plistlib.dumps(merged, fmt=plistlib.FMT_BINARY)
            lp_path.write_bytes(lp_bytes)
            assert plistlib.loads(lp_path.read_bytes()) == merged
            lp_sig = xpc_dir / "launchd.plist.sig"
            lp_cdhash = build_detached_codesig(lp_path, "org.unixnu.wifi.launchd-cache", lp_sig, page_shift=12)
            cdhashes["xpc/launchd.plist"] = lp_cdhash
            print(f"  xpc/launchd.plist cdhash={lp_cdhash} bytes={len(lp_bytes)} sig={lp_sig.stat().st_size}", flush=True)

    # ------------------------------------------------------------------
    # 3. IRIS33 VPU firmware (vpu33_4v.mbn)
    # ------------------------------------------------------------------
    print("[5/5] Staging SM8650 IRIS33 VPU firmware (vpu33_4v.mbn)...", flush=True)
    from stage_pad_iris_firmware import stage as stage_iris
    iris_report = stage_iris(OUT, PAD_ROOT / "out/power-caihong/oneplus/vpu33_4v.mbn")
    print(f"  vpu33_4v.mbn sha256={iris_report['sha256'][:16]}... bytes={iris_report['bytes']}", flush=True)

    report = {
        "built": True,
        "target": "ios27-24A446",
        "directories": {
            "wifi-bin": "wifi-bin",
            "etc/wifi": "etc/wifi",
            "xpc": "xpc",
            "bluetooth-bin": "bluetooth-bin",
            "bluetooth-lib": "bluetooth-lib",
            "firmware/ath12k/WCN7850/hw2.0": "firmware/ath12k/WCN7850/hw2.0",
            "firmware/qcom/sm8650/caihong": "firmware/qcom/sm8650/caihong",
        },
        "cdhashes": cdhashes,
    }
    (OUT / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"SUCCESS: Staged iPadOS 27 wireless + IRIS33 runtime ({len(cdhashes)} trust hashes) -> {OUT}", flush=True)


if __name__ == "__main__":
    main()
