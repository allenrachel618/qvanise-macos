#!/usr/bin/env python3
"""Cross-platform NT01 AVB boot image packer: swap kernel/toml/gpuaddon/ADT/trustcache
slices in an existing signed image, re-encode UNXNFAT1 (TianoCompress) and re-sign AVB.

Usage (Windows / Linux / macOS, Python 3.11+):
  python3 local_avb_pack.py --base <base.img> --out <out.img> \
      [--kernel <kernel.macho>] [--toml <unixnu.toml>] [--gpuaddon <gpuaddon>] \
      [--slice <name>=<file> ...]   # replace/insert a slice inside gpuaddon (e.g. LaunchDaemons plist)
  [--fat-cache <path>]              # cached decoded FAT (256MiB) to speed up repeats
  [--from-img <img>:<relpath>]      # source a replacement file from another image's FAT instead of local disk

Prints LOCAL_PACK_OK out=... size=... sha256=... elapsed=...
"""
import argparse
import hashlib
import struct
import sys
import tempfile
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import local_avb_repack as L  # noqa: E402

KM_REL = "EFI/UniXNU/Payloads/kernel.macho"
TOML_REL = "EFI/UniXNU/unixnu.toml"
GA_REL = "EFI/UniXNU/Payloads/kernel.macho.gpuaddon"


def img_find_unxn(path: str):
    data = Path(path).read_bytes()
    assert data[:8] == b"ANDROID!", "bad ANDROID! magic"
    ksz, rsz, osver, hsz = struct.unpack_from("<4I", data, 8)
    start = 4096 * max(1, -(-hsz // 4096))
    k = data[start:start + ksz]
    off, fsize, cnt = L.find_unxn(k)
    return data, start, ksz, osver, k, off, fsize


def read_from_image(path: str, rel: str) -> bytes:
    _, _, _, _, k, off, _ = img_find_unxn(path)
    fat = L.decode_unxn(L.extract_unxn_bytes(k, off))
    f = L.Fat32(bytearray(fat))
    return f.read_file(rel)


def pack_slice(name: str, mode: int, raw: bytes) -> bytes:
    enc = name.encode() + b"\x00"
    comp = zlib.compress(raw, 9)
    return (struct.pack("<IIQQ", len(enc), mode, len(raw), len(comp)) +
            enc + b"\x00" * ((-len(enc)) % 8) + comp + b"\x00" * ((-len(comp)) % 8))


def gpuaddon_replace(orig_ga: bytes, repl: dict[str, bytes]) -> bytes:
    magic, count, zero, total = struct.unpack_from("<8sIIQ", orig_ga, 0)
    assert magic == b"NGPUADD2" and total == len(orig_ga), "bad gpuaddon container"
    pos = 24
    slices, done = [], set()
    for _ in range(count):
        rec_start = pos
        plen, mode, size, csize = struct.unpack_from("<IIQQ", orig_ga, pos)
        pos += 24
        name = orig_ga[pos:pos + plen].split(b"\x00")[0].decode()
        pos += (plen + 7) // 8 * 8
        pos += (csize + 7) // 8 * 8
        if name in repl:
            slices.append(pack_slice(name, mode, repl[name]))
            done.add(name)
        else:
            slices.append(orig_ga[rec_start:pos])
    for name, raw in repl.items():
        if name not in done:
            slices.append(pack_slice(name, 0o644, raw))
    body = b"".join(slices)
    return b"NGPUADD2" + struct.pack("<IIQ", len(slices), 0, 24 + len(body)) + body


def main():
    t0 = time.time()
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--kernel")
    ap.add_argument("--toml")
    ap.add_argument("--gpuaddon")
    ap.add_argument("--slice", action="append", default=[])
    ap.add_argument("--from-img", action="append", default=[],
                    help="<img>:<fat-relpath> use that file as replacement (must match one of kernel/toml/gpuaddon by basename/rel)")
    ap.add_argument("--file", action="append", default=[],
                    help="<fat-relpath>=<local file> replace any file inside the FAT payload")
    ap.add_argument("--fat-cache")
    ap.add_argument("--verify-avb", action="store_true", default=True)
    a = ap.parse_args()

    reps = {}
    if a.kernel:
        reps[KM_REL] = Path(a.kernel).read_bytes()
    if a.toml:
        reps[TOML_REL] = Path(a.toml).read_bytes()
    if a.gpuaddon:
        reps[GA_REL] = Path(a.gpuaddon).read_bytes()
    for spec in a.from_img:
        img, rel = spec.split(":", 1)
        data = read_from_image(img, rel)
        print(f"sourced {rel} from {Path(img).name}: {len(data)} bytes", flush=True)
        reps[rel] = data
    for spec in a.file:
        rel, fp = spec.split("=", 1)
        reps[rel] = Path(fp).read_bytes()
        print(f"local file {rel}: {len(reps[rel])} bytes", flush=True)

    slice_files = {}
    for s in a.slice:
        name, fp = s.split("=", 1)
        slice_files[name] = Path(fp).read_bytes()

    if slice_files:
        if GA_REL not in reps:
            reps[GA_REL] = read_from_image(a.base, GA_REL)
            print(f"loaded base gpuaddon {len(reps[GA_REL])} bytes", flush=True)
        reps[GA_REL] = gpuaddon_replace(reps[GA_REL], slice_files)
        print(f"gpuaddon rebuilt with slices {list(slice_files)} -> {len(reps[GA_REL])} bytes", flush=True)

    data, start, ksz, osver, k, unxn_off, fat_size = img_find_unxn(a.base)
    prefix = k[:unxn_off]

    fat = None
    if a.fat_cache and Path(a.fat_cache).exists() and Path(a.fat_cache).stat().st_size == fat_size:
        fat = Path(a.fat_cache).read_bytes()
        print(f"using cached FAT ({time.time()-t0:.1f}s)", flush=True)
    if fat is None:
        fat = L.decode_unxn(L.extract_unxn_bytes(k, unxn_off))
        if a.fat_cache:
            Path(a.fat_cache).write_bytes(fat)
        print(f"decoded base FAT in {time.time()-t0:.1f}s", flush=True)

    fb = bytearray(fat)
    f32 = L.Fat32(fb)
    before = {p: hashlib.sha256(f32.read_file(p)).hexdigest() for p in (KM_REL, TOML_REL, GA_REL) if p not in reps}
    for rel, content in reps.items():
        f32.write_file(rel, content)
        back = f32.read_file(rel)
        assert back == content, f"readback mismatch for {rel}"
        print(f"replaced {rel}: {len(content)} bytes sha256={hashlib.sha256(content).hexdigest()[:16]}", flush=True)
    after = {p: hashlib.sha256(f32.read_file(p)).hexdigest() for p in before}
    assert before == after, "untouched payload changed!"

    enc = L.encode_unxn(bytes(fb))
    print(f"encoded UNXNFAT1 ({len(enc)} B) in {time.time()-t0:.1f}s", flush=True)

    combined = bytearray(prefix + enc)
    pad = (-len(combined)) % 4096
    if pad:
        combined.extend(b"\x00" * pad)
    if combined[56:60] == b"ARMd":
        struct.pack_into("<Q", combined, 0x10, len(combined))

    hdr = bytearray(4096)
    hdr[0:8] = b"ANDROID!"
    struct.pack_into("<4I", hdr, 8, len(combined), 0, osver, 1584)
    struct.pack_into("<I", hdr, 40, 4)
    struct.pack_into("<I", hdr, 1580, 0)
    with tempfile.TemporaryDirectory(prefix="avb_pack_") as td:
        raw_p = Path(td) / "boot_raw.img"
        raw_p.write_bytes(bytes(hdr) + bytes(combined))
        import subprocess
        r = subprocess.run([sys.executable, L.SIGN_PY, "--input", str(raw_p), "--output", a.out],
                           capture_output=True, text=True, timeout=300)
        if r.returncode != 0:
            raise RuntimeError(f"sign failed: {r.stdout}\n{r.stderr}")
        if r.stdout.strip():
            print(r.stdout.strip()[-500:], flush=True)
    sz = Path(a.out).stat().st_size
    sha = hashlib.sha256(Path(a.out).read_bytes()).hexdigest()
    print(f"LOCAL_PACK_OK out={a.out} size={sz} sha256={sha} elapsed={time.time()-t0:.1f}s", flush=True)


if __name__ == "__main__":
    main()
