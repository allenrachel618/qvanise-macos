#!/usr/bin/env python3
"""Fetch and decrypt iPadOS 27.0.1 (24A446, j820ap) IPSW components on Linux."""
import hashlib
import json
import os
from pathlib import Path
import plistlib
import struct
import subprocess
import sys
import tempfile
import zipfile

IPADOS_ROOT = Path(__file__).resolve().parents[1]
PAD_ROOT = IPADOS_ROOT.parent
sys.path.insert(0, "/root/uniXNU/scripts")
from unixnu import ipsw as unixnu_ipsw

URL = "https://updates.cdn-apple.com/2026FallFCS/6074e110-d48d-40c2-b0e8-b611520941a3/iPad17,1,iPad17,2,iPad17,3,iPad17,4_27.0.1_24A446_Restore.ipsw"
OUT = IPADOS_ROOT / ".cache/ipsw/24A446"
IPSW_TOOL = PAD_ROOT / ".cache/runtime-tools/ipsw"
LZFSE = PAD_ROOT / ".cache/pad-toolchain/bin/lzfse"

PINS = {
    "kernelcache_sha256": "38e6d9fa5f789b8228f4617ef4c6d2a3fd8ab564abdc9b62920f1db53fc1780a",
    "OS": {
        "component": "OS",
        "volume_uuid": "2F8E6EED-68D5-4261-B8A3-12571BAA2DD4",
        "sha256": "8a12cdad43f8f0d33dadcf01a800a560222baf40c05f71374c460ba57ba3a739",
    },
    "SystemOS": {
        "component": "Cryptex1,SystemOS",
        "volume_uuid": "F914C62A-AD00-47C6-8281-5746291C339A",
        "sha256": "d5b4873d35c85f96eaafaa31c59602b485afe33b5067eff1af67ba31204cdb4a",
    },
    "App": {
        "component": "Cryptex1,AppOS",
        "volume_uuid": None,
        "sha256": None,
    },
}


def sha256_file(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def extract_member(rf, zf, member: str, dest: Path, jobs: int = 32) -> Path:
    info = zf.getinfo(member)
    size = info.file_size
    if dest.is_file() and dest.stat().st_size == size:
        print(f"cached: {dest.name} ({size / (1<<20):.2f} MiB)", flush=True)
        return dest
    dest.parent.mkdir(parents=True, exist_ok=True)
    partial = dest.with_suffix(dest.suffix + ".partial")
    print(f"fetching: {member} ({size / (1<<20):.2f} MiB)...", flush=True)
    done = 0
    with zf.open(member) as src, partial.open("wb") as dst:
        with rf.prefetch(rf.tell(), info.compress_size, jobs):
            while chunk := src.read(8 << 20):
                dst.write(chunk)
                done += len(chunk)
                if done == size or done % (256 << 20) < (8 << 20):
                    print(f"  {dest.name}: {100*done/size:.1f}% ({done/(1<<20):.0f}/{size/(1<<20):.0f} MiB)", flush=True)
    if partial.stat().st_size != size:
        partial.unlink(missing_ok=True)
        raise SystemExit(f"incomplete download for {member}")
    partial.rename(dest)
    return dest


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    rf = unixnu_ipsw.RangeFile(URL)
    zf = zipfile.ZipFile(rf)
    manifest = plistlib.loads(zf.read("BuildManifest.plist"))
    ident = next(
        b for b in manifest["BuildIdentities"]
        if b["Info"]["DeviceClass"] == "j820ap"
        and b["Info"]["RestoreBehavior"] == "Erase"
        and int(b["ApChipID"], 16) == 33090
        and int(b["ApBoardID"], 16) == 12
    )
    m = ident["Manifest"]

    # 1. Small components: KernelCache, DeviceTree, TrustCaches
    small = {}
    for comp in ("KernelCache", "DeviceTree", "StaticTrustCache", "Cryptex1,SystemTrustCache", "Cryptex1,AppTrustCache"):
        member = m[comp]["Info"]["Path"]
        dest = OUT / Path(member).name
        extract_member(rf, zf, member, dest, jobs=8)
        small[comp] = str(dest)

    # 2. Decompress KernelCache
    kc_out = OUT / "kernelcache.decompressed"
    if not kc_out.is_file() or sha256_file(kc_out) != PINS["kernelcache_sha256"]:
        payload = unixnu_ipsw.im4p_payload(Path(small["KernelCache"]).read_bytes())
        lzfse_in = OUT / "kc.lzfse"
        lzfse_raw = OUT / "kc.raw"
        lzfse_in.write_bytes(payload)
        subprocess.run([str(LZFSE), "-decode", "-i", str(lzfse_in), "-o", str(lzfse_raw)], check=True)
        fat = lzfse_raw.read_bytes()
        if fat[:4] == b"\xca\xfe\xba\xbe":
            cnt = struct.unpack(">I", fat[4:8])[0]
            slices = [struct.unpack(">5I", fat[8 + 20 * i : 28 + 20 * i]) for i in range(cnt)]
            arm64 = [s for s in slices if s[0] == 0x0100000c]
            assert len(arm64) == 1
            fat = fat[arm64[0][2] : arm64[0][2] + arm64[0][3]]
        assert fat[:4] == b"\xcf\xfa\xed\xfe"
        kc_out.write_bytes(fat)
        lzfse_in.unlink(missing_ok=True)
        lzfse_raw.unlink(missing_ok=True)
        got = sha256_file(kc_out)
        if got != PINS["kernelcache_sha256"]:
            raise SystemExit(f"kernelcache sha256 mismatch: {got}")
    print(f"kernelcache.decompressed OK: {PINS['kernelcache_sha256']}", flush=True)

    # 3. Extract & decrypt OS, SystemOS, App images (deleting .aea after decrypt to save disk)
    images = {}
    for name in ("OS", "SystemOS", "App"):
        spec = PINS[name]
        comp = spec["component"]
        member = m[comp]["Info"]["Path"]
        plain_name = Path(member).name.removesuffix(".aea")
        plain = OUT / plain_name
        expected = spec["sha256"]
        if plain.is_file() and (expected is None or sha256_file(plain) == expected):
            print(f"{name}: cached plaintext OK ({plain.name})", flush=True)
        else:
            raw_dl = OUT / Path(member).name
            extract_member(rf, zf, member, raw_dl, jobs=32)
            if raw_dl.suffix == ".aea":
                with tempfile.TemporaryDirectory(dir=OUT, prefix=".aea-") as td:
                    work = Path(td)
                    print(f"decrypting {raw_dl.name}...", flush=True)
                    subprocess.run([str(IPSW_TOOL), "fw", "aea", str(raw_dl), "--output", str(work)], check=True)
                    cand = work / plain_name
                    if not cand.is_file():
                        raise SystemExit(f"missing decrypted output {cand}")
                    got = sha256_file(cand)
                    if expected and got != expected:
                        raise SystemExit(f"{name} sha256 mismatch: {got} != {expected}")
                    cand.replace(plain)
                # Remove encrypted .aea to preserve host disk space
                raw_dl.unlink(missing_ok=True)
                print(f"{name}: decrypted & verified OK, removed .aea", flush=True)
            else:
                got = sha256_file(raw_dl)
                if expected and got != expected:
                    raise SystemExit(f"{name} sha256 mismatch: {got} != {expected}")
                plain = raw_dl

        hdr = plain.open("rb").read(4096)
        assert hdr[32:36] == b"NXSB", f"{name} is not raw APFS container"
        got_sha = expected or sha256_file(plain)
        images[name] = {
            "component": comp,
            "image": str(plain),
            "image_bytes": plain.stat().st_size,
            "sha256": got_sha,
            "volume_uuid": spec["volume_uuid"],
        }

    report = {
        "os_profile": "ipados-27.0.1-24A446",
        "ipsw_build": "24A446",
        "device_class": "j820ap",
        "product": "iPad17,3",
        "kernelcache": str(kc_out),
        "kernelcache_sha256": PINS["kernelcache_sha256"],
        "small_components": small,
        "images": images,
    }
    (IPADOS_ROOT / "evidence/ipados27-ipsw-inputs.json").write_text(json.dumps(report, indent=2) + "\n")
    print("ALL iPadOS 27.0.1 (24A446) IPSW inputs ready!", flush=True)


if __name__ == "__main__":
    main()
