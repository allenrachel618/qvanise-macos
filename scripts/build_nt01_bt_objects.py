#!/usr/bin/env python3
"""Stage & compile NT01 Bluetooth (ported from BSD-2-Clause caihong PadBluetooth) on Mac.

Produces libNt01Bt.a from QcaBluetooth + Linux btqca + adapted board glue, using
NT01 XNU compile records. Prints undefined symbols summary. No big SSH traffic.
"""
import base64
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

os.environ["PATH"] = "/Users/chuzu/.qvanise-bin:/opt/homebrew/bin:" + os.environ.get("PATH", "")
HOME = Path.home()
U = HOME / "nt01-ref-work/src/unixnu"
DEVICE = HOME / "nt01-ref-work/src/nt01-device"
ROOT = U / "out/nt01/macos-27.3-26C5035r/nt01_macos/tree"
W = HOME / "nt01-ref-work/bt-port"
if W.exists():
    shutil.rmtree(W)
W.mkdir(parents=True)
INC = W / "inc"
INC.mkdir()


def run(cmd, **kw):
    print("+", " ".join(str(x) for x in cmd)[:160], flush=True)
    r = subprocess.run([str(x) for x in cmd], capture_output=True, text=True, **kw)
    if r.returncode != 0:
        print("FAILED rc=", r.returncode, "\nSTDOUT:", (r.stdout or "")[-2000:], "\nSTDERR:", (r.stderr or "")[-3000:], flush=True)
        raise RuntimeError("command failed")
    return r.stdout


# 1. QcaBluetooth pinned tarball
qpin = "f61266ce4e54bafd0986f967201b0fcc77406f6f"
run(["curl", "-sSL", "--fail", "--max-time", "60", "-o", W / "qbt.tar.gz",
     f"https://codeload.github.com/UniXNU/QcaBluetooth/tar.gz/{qpin}"])
with tarfile.open(W / "qbt.tar.gz") as tf:
    for m in tf.getmembers():
        rel = m.name.split("/", 1)[1] if "/" in m.name else ""
        if rel:
            m.name = rel
            tf.extract(m, W / "qbt")
QBT = W / "qbt"

# 2. caihong tarball (only extract needed package files + tty patch)
cpin_url = "https://codeload.github.com/breezeczz/UniXNU-caihong/tar.gz/main"
run(["curl", "-sSL", "--fail", "--max-time", "90", "-o", W / "caihong.tar.gz", cpin_url])
want_c = {
    "package/PadBluetooth.cpp", "package/PadBluetoothHci.h", "package/PadBluetoothHciShim.inc",
    "package/PadQupSerialVote.cpp", "package/PadQupSerialVote.h",
    "patches/bluetooth/qbt_tty.patch",
}
with tarfile.open(W / "caihong.tar.gz") as tf:
    for m in tf.getmembers():
        rel = m.name.split("/", 1)[1] if "/" in m.name else ""
        if rel in want_c:
            m.name = rel
            tf.extract(m, W / "cai")

# 3. Linux btqca.c / btqca.h via api.github.com
lock = json.loads((QBT / "tools/source-lock.json").read_text())
repo = lock["repository"].split("github.com/")[-1]
linux_dir = W / "linux"
linux_dir.mkdir()
for src_rel in lock["files"]:
    fname = Path(src_rel).name
    api = f"https://api.github.com/repos/{repo}/contents/{src_rel}?ref={lock['commit']}"
    content = None
    for _ in range(4):
        try:
            r = run(["curl", "-sSL", "--fail", "--max-time", "45", "-H", "Accept: application/vnd.github+json", api])
            content = base64.b64decode(json.loads(r)["content"])
            break
        except Exception as e:
            print("retry api fetch", fname, e, flush=True)
    assert content and hashlib.sha256(content).hexdigest() == lock["files"][src_rel]
    (linux_dir / fname).write_bytes(content)

# 4. Firmware via raw.githubusercontent (fallback to URL mirrors on failure)
fman = [
    ("hmtbtfw20.tlv", 231484, "e757354efe4af4260b47ca98da9023e8d90120f3652e836dfb2b72c5d9fb2720"),
    ("hmtnv20.bin", 9036, "8c54ce84da45b71d8d5ec4063cd3d508a4083e0dd0dfb9e11fb7baed383a51e4"),
]
fw_base = "https://raw.githubusercontent.com/ianchb/sheng-firmware/053da477a5c338ac28d7c1c869e8c3ff7ca24d11/qca/"
fw_data = {}
for name, size, sha in fman:
    data = None
    for _ in range(3):
        try:
            run(["curl", "-sSL", "--fail", "--max-time", "40", "-o", W / name, fw_base + name])
            data = (W / name).read_bytes()
            break
        except Exception as e:
            print("retry fw", name, e, flush=True)
    assert data and len(data) == size and hashlib.sha256(data).hexdigest() == sha, f"fw {name} missing/mismatch"
    fw_data[name] = data
print("firmware verified OK", flush=True)

# 5. Patch qbt_tty.c with caihong patch
shutil.copyfile(QBT / "src/qbt_tty.c", W / "qbt_tty_board.c")
run(["patch", "--silent", "--batch", "--fuzz=0", W / "qbt_tty_board.c"],
    input=None) if False else None
p = subprocess.run(["patch", "--silent", "--batch", "--fuzz=0", str(W / "qbt_tty_board.c")],
                   input=(W / "cai/patches/bluetooth/qbt_tty.patch").read_bytes(), capture_output=True)
assert p.returncode == 0, p.stderr.decode(errors="replace")
print("qbt_tty patched OK", flush=True)

# 6. Firmware blob header
fw_h = ["#pragma once\n#include <stdint.h>\n"]
for var, name in (("kNtBtTlv", "hmtbtfw20.tlv"), ("kNtBtNv", "hmtnv20.bin")):
    b = fw_data[name]
    rows = [",".join(f"0x{x:02x}" for x in b[i:i + 32]) for i in range(0, len(b), 32)]
    fw_h.append(f'__attribute__((section("__DATA,__data"))) static uint8_t {var}[{len(b)}] = {{\n' + ",\n".join(rows) + "\n};\n")
stock_rows = []
for name in ("hmtbtfw20.tlv", "hmtnv20.bin"):
    b = fw_data[name]
    dig = ", ".join(f"0x{x:02x}" for x in hashlib.sha256(b).digest())
    prop = "tlv" if name.endswith("tlv") else "nv"
    var = "kNtBtTlv" if prop == "tlv" else "kNtBtNv"
    stock_rows.append(f'{{"{name}", {var}, {len(b)}u, {{{dig}}}}},')
(INC / "Nt01BtFwBlob.h").write_text("\n".join(fw_h))

# 7. Adapt PadBluetooth.cpp -> Nt01BtDriver.cpp (minimal board-specific replacements)
s = (W / "cai/package/PadBluetooth.cpp").read_text()

old_addr_start = s.index('extern "C" bool opd2404_bluetooth_read_public_address(uint8_t out[6]) {')
old_addr_end = s.index("\nnamespace {", old_addr_start)
new_addr = '''extern "C" bool opd2404_bluetooth_read_public_address(uint8_t out[6]) {
    // NT01: deterministic locally-administered MAC from unique-chip-id (FNV-1a 64).
    // For personal RAM testing; replace with stock BDADDR after reading from HyperOS.
    auto *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    auto *ident = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
    uint64_t h = 0xcbf29ce484222325ULL;
    const char prefix[] = "unixnu-bluetooth";
    for (unsigned i = 0; i < sizeof(prefix) - 1; ++i) { h ^= (uint8_t)prefix[i]; h *= 0x100000001b3ULL; }
    const uint8_t *p = (ident && ident->getLength() >= 8) ? static_cast<const uint8_t *>(ident->getBytesNoCopy()) : nullptr;
    for (unsigned i = 0; i < 8; ++i) { h ^= p ? p[i] : (uint8_t)(0x41u + i); h *= 0x100000001b3ULL; }
    OSSafeReleaseNULL(ident);
    OSSafeReleaseNULL(chosen);
    for (int i = 0; i < 6; ++i) out[i] = (uint8_t)((h >> (i * 8)) & 0xffu);
    out[0] = (uint8_t)((out[0] & 0xfeu) | 0x02u);
    return true;
}
'''
s = s[:old_addr_start] + new_addr + s[old_addr_end:]

gf_start = s.index("int getFirmware(void *, const char *name, const uint8_t **bytes, size_t *size) {")
gf_end = s.index("\nvoid dropFirmware(", gf_start)
new_gf = '''int getFirmware(void *, const char *name, const uint8_t **bytes, size_t *size) {
    struct Entry { const char *name; const uint8_t *data; size_t size; uint8_t digest[32]; };
    static const struct Entry stock[] = {
#include "Nt01BtStockTable.inc"
    };
    *bytes = nullptr;
    *size = 0;
    for (const auto &f : stock) {
        if (strcmp(name, f.name)) continue;
        uint8_t digest[SHA256_DIGEST_LENGTH];
        SHA256_CTX hash;
        SHA256_Init(&hash);
        SHA256_Update(&hash, f.data, f.size);
        SHA256_Final(digest, &hash);
        if (memcmp(digest, f.digest, sizeof(digest))) return -EIO;
        *bytes = f.data;
        *size = f.size;
        return 0;
    }
    return -ENOENT;
}
'''
s = s[:gf_start] + new_gf + s[gf_end:]
s = s.replace('printf("[caihong bluetooth] %s\\n",line)', 'printf("[nt01 bluetooth] %s\\n",line)')
s = s.replace("OPD2404 bluetooth:", "NT01 bluetooth:").replace("OPD2404 hci-", "NT01 hci-").replace("OPD2404 bt-shim:", "NT01 bt-shim:")
s = '#include "Nt01BtFwBlob.h"\n' + s
(W / "Nt01BtDriver.cpp").write_text(s)

# Stock table with array pointers (C++ aggregate of pointer to const array decays fine? Use explicit pointers)
st_lines = []
for name in ("hmtbtfw20.tlv", "hmtnv20.bin"):
    b = fw_data[name]
    dig = ", ".join(f"0x{x:02x}" for x in hashlib.sha256(b).digest())
    var = "kNtBtTlv" if name.endswith("tlv") else "kNtBtNv"
    st_lines.append(f'{{"{name}", const_cast<const uint8_t *>({var}), {len(b)}u, {{{dig}}}}},')
(INC / "Nt01BtStockTable.inc").write_text("\n".join(st_lines) + "\n")

# Remove now-unused stock_rows loop leftovers (harmless python var)
for fname in ("PadBluetoothHci.h", "PadBluetoothHciShim.inc", "PadQupSerialVote.h"):
    shutil.copyfile(W / "cai/package" / fname, INC / fname)
shutil.copyfile(W / "cai/package/PadQupSerialVote.cpp", W / "PadQupSerialVote.cpp")

# 8. Compile with NT01 records
os.environ["NT01_TOUCH_FW_PATH"] = str(HOME / "nt01-ref-work/fw/novatek_ts_fw.bin")
os.environ["UNIXNU_DEVICE"] = str(DEVICE)
sys.path.insert(0, str(ROOT / "scripts"))
from kernel_target import check_object  # noqa: E402

iphone_sdk = subprocess.check_output(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"], text=True).strip()
os.environ["SDKROOT"] = iphone_sdk

cbsd = json.loads("[" + (ROOT / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/bsd/DEVELOPMENT/kern_exec.o.json").read_text().strip().rstrip(",") + "]")[0]
cpp_rec = json.loads((ROOT / "build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT/IOPlatformExpert.cpo.json").read_text().strip().rstrip(","))


def compile_unit(rec, src, dst, extra):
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
        elif val == "-Xclang" and args[idx + 1].startswith("-W"):
            idx += 1
        elif not val.startswith("-W"):
            cmd.append(val)
        idx += 1
    cmd += ["-Os", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
            "-I", str(ROOT / ".cache/xnu-work/osfmk"), *extra]
    r = subprocess.run([str(x) for x in cmd], cwd=rec["directory"], capture_output=True, text=True)
    log_p = dst.with_suffix(".compile.log")
    log_p.write_text((r.stdout or "") + "\n" + (r.stderr or ""))
    if r.returncode != 0:
        print(f"=== COMPILE FAILED {src.name} (log {log_p}) ===\n" + (r.stderr or "")[-5000:], flush=True)
        raise SystemExit(1)
    elif (r.stderr or "").strip():
        print(f"[warn {src.name}] " + r.stderr[-1200:], flush=True)
    data = dst.read_bytes()
    assert data[:4] == bytes.fromhex("cffaedfe") and data[4:8] == b"\x0c\x00\x00\x01", f"bad object {dst}"


objs = []
inc_flags = ["-I", str(INC), "-I", str(QBT / "include"), "-I", str(QBT / "src"), "-I", str(QBT / "shim"), "-I", str(linux_dir),
             "-I", str(DEVICE / "package")]
common_tail = ("-Wno-error", "-Wno-sign-compare", "-mgeneral-regs-only", "-isysroot", iphone_sdk)

c_items = [
    (QBT / "src/qbt_core.c", "qbt_core.o"),
    (QBT / "src/qbt_linux.c", "qbt_linux.o"),
    (W / "qbt_tty_board.c", "qbt_tty.o"),
    (linux_dir / "btqca.c", "btqca.o"),
]
for src, oname in c_items:
    dst = W / oname
    compile_unit(cbsd, src, dst, common_tail + tuple(inc_flags))
    objs.append(dst)
    print("compiled C OK", oname, flush=True)

cpp_extra = ("-Wno-unknown-warning-option", "-Wno-unnecessary-virtual-specifier", "-Wno-c99-designator",
             "-Wno-reorder-init-list", "-Wno-deprecated-enum-enum-conversion")
for src, oname in ((W / "Nt01BtDriver.cpp", "Nt01BtDriver.o"), (W / "PadQupSerialVote.cpp", "PadQupSerialVote.o")):
    dst = W / oname
    compile_unit(cpp_rec, src, dst, cpp_extra + common_tail + tuple(inc_flags))
    d = dst.read_bytes()
    assert d[:4] == bytes.fromhex("cffaedfe") and struct.unpack_from("<I", d, 12)[0] == 1, f"bad MH_OBJECT {src}"
    objs.append(dst)
    print("compiled C++ OK", oname, flush=True)

lib_a = W / "libNt01Bt.a"
if lib_a.exists():
    lib_a.unlink()
run(["xcrun", "ar", "rcs", lib_a] + objs)
run(["xcrun", "ranlib", lib_a])
lib_sha = hashlib.sha256(lib_a.read_bytes()).hexdigest()

undef = run(["xcrun", "nm", "-u", lib_a])
opd_defs = run(["xcrun", "nm", "-g", lib_a])
open_syms = [ln.split()[-1] for ln in undef.splitlines() if ln.strip()]
print("total undefined refs across archive members:", len(open_syms))
print("sample undefined:", sorted(set(open_syms))[:40])
print(f"BT_OBJ_BUILD_OK {lib_a} sha256={lib_sha} size={lib_a.stat().st_size}", flush=True)
