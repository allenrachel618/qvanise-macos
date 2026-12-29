#!/usr/bin/env python3
"""Restore the original 26C62 kernelcache used by the ABI archive builders.

archive-10..12 (PMGR, watchdog, display) read the decompressed original macOS
kernelcache from out/build/ipsw/<build>/kernelcache.decompressed and pin its
sha256. out/ is a build output, so a clean runner restores the file from the
IPSW in board.toml [ipsw]: the KernelCache member of the Erase build identity
for the board's OS profile is read over HTTP Range, checked against the
BuildManifest sha384 digest, decoded from LZFSE, and checked against the
[ipsw] kernelcache_sha256 pin. The file is a build output only; it is never
committed or printed as private material.
"""
import hashlib
import os
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile
import tomllib
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(8 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def decode_command(packed, raw):
    if sys.platform == "darwin":
        candidates = [shutil.which("compression_tool"), "/usr/bin/compression_tool"]
        for candidate in candidates:
            if candidate and Path(candidate).is_file():
                return [candidate, "-decode", "-a", "lzfse", "-i", str(packed), "-o", str(raw)]
        raise SystemExit("compression_tool not found (macOS /usr/bin/compression_tool is required to decode LZFSE)")
    for candidate in (shutil.which("lzfse"), "/opt/unixnu-linux/bin/lzfse"):
        if candidate and Path(candidate).is_file():
            return [candidate, "-decode", "-i", str(packed), "-o", str(raw)]
    raise SystemExit("lzfse not found (Linux: scripts/linux/setup-toolchain.py provides it)")


def main():
    board = tomllib.loads((ROOT / "board.toml").read_text())
    unixnu = Path(os.environ.get("UNIXNU_ROOT", str((ROOT / "../../UniXNU").resolve()))).resolve()
    profile_name = board["board"]["os_profile"]
    profile = tomllib.loads((unixnu / "profiles/os" / profile_name / "profile.toml").read_text())
    config = dict(profile.get("ipsw", {}))
    config.update(board.get("ipsw", {}))
    build = config["build"]
    pin = config.get("kernelcache_sha256")
    if not pin or len(pin) != 64:
        raise SystemExit("board.toml [ipsw] kernelcache_sha256 pin is required for the original collection")
    destination = ROOT / f"out/build/ipsw/{build}/kernelcache.decompressed"
    if destination.is_file() and sha256_file(destination) == pin:
        print(f"kernelcache ready: {destination} sha256={pin} bytes={destination.stat().st_size}")
        return

    sys.path.insert(0, str(unixnu / "scripts"))
    from unixnu.ipsw import RangeFile, im4p_payload

    url = config["url"]
    print(f"kernelcache: fetching KernelCache for {config['product']} {config['version']} ({build}) from IPSW", flush=True)
    stream = RangeFile(url)
    archive = zipfile.ZipFile(stream)
    manifest = plistlib.loads(archive.read("BuildManifest.plist"))
    if (manifest["ProductVersion"], manifest["ProductBuildVersion"]) != (config["version"], build):
        raise SystemExit(f"IPSW is {manifest['ProductVersion']} {manifest['ProductBuildVersion']}, board expects {config['version']} {build}")
    if config["product"] not in manifest["SupportedProductTypes"]:
        raise SystemExit(f"IPSW does not support product {config['product']}")
    identity = next((item for item in manifest["BuildIdentities"]
                     if item["Info"]["DeviceClass"] == config["device_class"]
                     and item["Info"]["RestoreBehavior"] == "Erase"
                     and int(item["ApChipID"], 16) == int(config["chip_id"])
                     and int(item["ApBoardID"], 16) == int(config["board_id"])), None)
    if identity is None:
        raise SystemExit(f"no Erase build identity for {config['device_class']} in this IPSW")
    entry = identity["Manifest"]["KernelCache"]
    member = entry["Info"]["Path"]
    digest = entry["Digest"]
    info = archive.getinfo(member)
    print(f"kernelcache: {member} ({info.file_size >> 20} MiB packed)", flush=True)

    with tempfile.TemporaryDirectory(prefix="qvanise-kernelcache-") as temporary:
        work = Path(temporary)
        packed = work / Path(member).name
        done = 0
        with archive.open(member) as source, packed.open("wb") as target:
            with stream.prefetch(stream.tell(), info.compress_size, 32):
                while True:
                    chunk = source.read(8 << 20)
                    if not chunk:
                        break
                    target.write(chunk)
                    done += len(chunk)
        if done != info.file_size:
            raise SystemExit(f"incomplete KernelCache download: {done} of {info.file_size}")
        if hashlib.sha384(packed.read_bytes()).digest() != digest:
            raise SystemExit("KernelCache sha384 differs from the BuildManifest digest")
        payload = work / "kernelcache.lzfse"
        raw = work / "kernelcache.fat"
        payload.write_bytes(im4p_payload(packed.read_bytes()))
        result = subprocess.run(decode_command(payload, raw), capture_output=True, text=True)
        if result.returncode:
            raise SystemExit(f"LZFSE decode failed: {result.stderr.strip()}")
        data = raw.read_bytes()
        if data[:4] == b"\xca\xfe\xba\xbe":
            count = struct.unpack(">I", data[4:8])[0]
            slices = [struct.unpack(">5I", data[8 + 20 * index:28 + 20 * index]) for index in range(count)]
            arm64 = [value for value in slices if value[0] == 0x0100000C]
            if len(arm64) != 1:
                raise SystemExit(f"expected one arm64 slice in the kernelcache, found {len(arm64)}")
            _, _, offset, size, _ = arm64[0]
            data = data[offset:offset + size]
        if data[:4] != b"\xcf\xfa\xed\xfe":
            raise SystemExit("decompressed kernelcache is not a 64-bit Mach-O")
        actual = sha256_bytes(data)
        if actual != pin:
            raise SystemExit(f"kernelcache sha256 {actual} does not match board.toml [ipsw] pin {pin}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        staging = destination.with_name(destination.name + ".partial")
        staging.write_bytes(data)
        os.replace(staging, destination)
    print(f"kernelcache ready: {destination} sha256={pin} bytes={destination.stat().st_size}")


if __name__ == "__main__":
    main()
