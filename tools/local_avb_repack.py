#!/usr/bin/env python3
"""Cross-platform NT01 AVB boot image repacker.

Decodes the UNXNFAT1 (UEFI/Tiano compressed FAT) payload embedded in an NT01
Android boot v4 image, surgically replaces files inside its FAT32, re-encodes
with TianoCompress and re-signs the AVB0/AVBf structures.

TianoCompress is looked up from, in order:
  * $TIANO_COMPRESS
  * tools/tiano/bin/<platform>/TianoCompress[.exe]  (shipped for Linux/Windows/macOS)
  * `TianoCompress` on PATH
If only the source is present (any mac/Linux host with a C compiler),
tools/tiano/build.sh is invoked once to build the binary.

Usage:
  python3 tools/local_avb_repack.py <base.img> <unixnu.toml> <out.img> [fat-cache]
  (most users want tools/local_avb_pack.py instead)
"""
import hashlib
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
SIGN_PY = str(TOOLS_DIR.parent / "scripts" / "sign-nt01-boot-avb.py")


def tiano_bin() -> str:
    env = os.environ.get("TIANO_COMPRESS", "").strip()
    if env and Path(env).is_file():
        return env
    if sys.platform.startswith("win"):
        rel = "windows-x86_64/TianoCompress.exe"
        name = "TianoCompress.exe"
    elif sys.platform == "darwin":
        rel = "macos-arm64/TianoCompress"
        name = "TianoCompress"
    else:
        rel = "linux-x86_64/TianoCompress"
        name = "TianoCompress"
    p = TOOLS_DIR / "tiano" / "bin" / rel
    if not p.is_file():
        build = TOOLS_DIR / "tiano" / "build.sh"
        if build.is_file():
            subprocess.run(["sh", str(build)], check=False, capture_output=True)
    if p.is_file():
        return str(p)
    found = shutil.which(name)
    if found:
        return found
    raise FileNotFoundError("TianoCompress not found; run tools/tiano/build.sh or set TIANO_COMPRESS")
UNXN_MAGIC = b"UNXNFAT1"
CHUNK = 1024 * 1024
PART_BYTES = 0x6000000  # 96 MiB


def find_unxn(k: bytes):
    pos = 0
    while True:
        i = k.find(UNXN_MAGIC, pos)
        if i == -1:
            raise ValueError("no valid UNXNFAT1 header found in kernel segment")
        if i + 24 <= len(k):
            magic, size, chunk, count = struct.unpack_from("<8sQII", k, i)
            if chunk == CHUNK and size % 512 == 0 and 0 < size <= 1024**3 and count == (size + chunk - 1) // chunk:
                if i + 24 + 8 * count <= len(k):
                    return i, size, count
        pos = i + 1


def decode_unxn(unxn: bytes, cache_file: Path | None = None) -> bytes:
    magic, size, chunk, count = struct.unpack_from("<8sQII", unxn, 0)
    entries = [struct.unpack_from("<II", unxn, 24 + 8 * i) for i in range(count)]
    out = bytearray()
    with tempfile.TemporaryDirectory(prefix="unxn_dec_") as td:
        td = Path(td)
        for idx, (off, ln) in enumerate(entries):
            if off < 24 + 8 * count or ln < 8 or off + ln > len(unxn):
                raise ValueError(f"bad chunk {idx} off={off} len={ln}")
            (td / "c").write_bytes(unxn[off:off + ln])
            subprocess.run([tiano_bin(), "-d", "--uefi", "-q", "-o", str(td / "u"), str(td / "c")], check=True, capture_output=True)
            data = (td / "u").read_bytes()
            expect = min(chunk, size - idx * chunk)
            if len(data) != expect:
                raise ValueError(f"chunk {idx} decoded {len(data)} != {expect}")
            out.extend(data)
            (td / "u").unlink()
    assert len(out) == size
    if cache_file is not None:
        cache_file.write_bytes(out)
    return bytes(out)


def encode_unxn(fat: bytes) -> bytes:
    size = len(fat)
    assert size % 512 == 0 and 0 < size <= 1024**3
    count = (size + CHUNK - 1) // CHUNK
    buf = bytearray()
    buf += struct.pack("<8sQII", UNXN_MAGIC, size, CHUNK, count)
    buf += bytes(8 * count)
    entries = []
    with tempfile.TemporaryDirectory(prefix="unxn_enc_") as td:
        td = Path(td)
        for idx in range(count):
            piece = fat[idx * CHUNK:(idx + 1) * CHUNK]
            (td / "u").write_bytes(piece)
            subprocess.run([tiano_bin(), "-e", "--uefi", "-q", "-o", str(td / "c"), str(td / "u")], check=True, capture_output=True)
            comp = (td / "c").read_bytes()
            entries.append((len(buf), len(comp)))
            buf.extend(comp)
            pad = (-len(buf)) % 8
            if pad:
                buf.extend(b"\x00" * pad)
            (td / "c").unlink()
    for i, (off, ln) in enumerate(entries):
        struct.pack_into("<II", buf, 24 + 8 * i, off, ln)
    return bytes(buf)


class Fat32:
    def __init__(self, data: bytearray):
        self.data = data
        bps = struct.unpack_from("<H", data, 11)[0]
        spc = data[13]
        rsvd = struct.unpack_from("<H", data, 14)[0]
        nfats = data[16]
        fatsz = struct.unpack_from("<I", data, 36)[0]
        self.bps, self.spc, self.clus_sz = bps, spc, bps * spc
        self.fat_off = rsvd * bps
        self.fat_len = fatsz * bps
        self.data_off = (rsvd + nfats * fatsz) * bps
        self.root_clus = struct.unpack_from("<I", data, 44)[0]

    def next_clus(self, c: int) -> int:
        v = struct.unpack_from("<I", self.data, self.fat_off + c * 4)[0] & 0x0FFFFFFF
        return v

    def chain(self, first: int):
        if first < 2:
            return []
        out = []
        c = first
        seen = set()
        while 2 <= c < 0x0FFFFFF8:
            if c in seen:
                raise ValueError("FAT cluster loop")
            seen.add(c)
            out.append(c)
            c = self.next_clus(c)
            if len(out) > 2000000:
                raise ValueError("chain too long")
        return out

    def read_chain_bytes(self, chain):
        return b"".join(bytes(self.data[self.data_off + (c - 2) * self.clus_sz: self.data_off + (c - 2) * self.clus_sz + self.clus_sz]) for c in chain)

    def dir_entries(self, clus: int):
        raw = self.read_chain_bytes(self.chain(clus))
        base_off = self.data_off + (self.chain(clus)[0] - 2) * self.clus_sz
        ents = []
        i = 0
        while i + 32 <= len(raw):
            e = raw[i:i + 32]
            if e[0] == 0:
                break
            if e[0] != 0xE5 and e[11] != 0x0F:
                lfn_parts = []
                j = i
                # collect preceding LFN entries
                prev = []
                p = i - 32
                while p >= 0 and raw[p + 11] == 0x0F:
                    prev.insert(0, raw[p:p + 32])
                    p -= 32
                name_lfn = None
                if prev:
                    s = ""
                    for le in prev:
                        seq = le[0] & 0x3F
                        part = le[1:11] + le[14:26] + le[28:32]
                        s = part.decode("utf-16le", "ignore") + s  # keep sequence order via prev order below
                    # proper order: entries are stored n|LAST, ..., 1 -> reverse for name assembly
                    parts_sorted = sorted(prev, key=lambda le: le[0] & 0x3F)
                    s = b"".join(le[1:11] + le[14:26] + le[28:32] for le in parts_sorted).decode("utf-16le", "ignore")
                    name_lfn = s.split("\x00")[0].rstrip("\uffff")
                short = e[0:8].decode("ascii", "ignore").rstrip() + ("." + e[8:11].decode("ascii", "ignore").rstrip() if e[8:11].strip() else "")
                name = name_lfn or short
                first = (struct.unpack_from("<H", e, 20)[0] << 16) | struct.unpack_from("<H", e, 26)[0]
                size = struct.unpack_from("<I", e, 28)[0]
                # compute actual byte offset in self.data for entry start: find which cluster holds i
                abs_off = self._raw_index_to_offset(i, clus)
                ents.append({"name": name, "short": short, "attr": e[11], "first": first, "size": size, "off": abs_off})
            i += 32
        return ents

    def _raw_index_to_offset(self, idx_in_dir, dir_clus):
        chain = self.chain(dir_clus)
        c_idx = idx_in_dir // self.clus_sz
        rem = idx_in_dir % self.clus_sz
        return self.data_off + (chain[c_idx] - 2) * self.clus_sz + rem

    def list_dir(self, path_parts):
        clus = self.root_clus
        for part in path_parts:
            ents = self.dir_entries(clus)
            m = [e for e in ents if e["name"].lower() == part.lower() or e["short"].lower() == part.lower()]
            if not m:
                raise FileNotFoundError(f"{part} not in dir")
            clus = m[0]["first"]
        return self.dir_entries(clus)

    def find_file(self, path):
        parts = path.strip("/").split("/")
        parent = self.list_dir(parts[:-1])
        target = parts[-1].lower()
        m = [e for e in parent if e["name"].lower() == target or e["short"].lower() == target]
        if not m:
            raise FileNotFoundError(path)
        return m[0]

    def read_file(self, path) -> bytes:
        e = self.find_file(path)
        chain = self.chain(e["first"])
        raw = self.read_chain_bytes(chain)
        return raw[:e["size"]]

    def write_file(self, path, content: bytes):
        e = self.find_file(path)
        chain = self.chain(e["first"])
        need = max(1, math.ceil(len(content) / self.clus_sz))
        if need > len(chain):
            # allocate free clusters and link
            new_cl = []
            for c in range(3, self.fat_len // 4):
                if self.next_clus(c) == 0 and c not in chain and c not in new_cl:
                    new_cl.append(c)
                    if len(chain) + len(new_cl) >= need:
                        break
            assert len(chain) + len(new_cl) >= need, "FAT full"
            full_chain = chain + new_cl
            for i in range(len(full_chain) - 1):
                struct.pack_into("<I", self.data, self.fat_off + full_chain[i] * 4, (full_chain[i + 1]) & 0x0FFFFFFF)
                # mirror FAT 2 if nfats >= 2: update via offset in FAT 2
            # update all FAT copies properly: compute FAT stride
            fatsz = struct.unpack_from("<I", self.data, 36)[0]
            nfats = self.data[16]
            for fi in range(nfats):
                base = (struct.unpack_from("<H", self.data, 14)[0] + fi * fatsz) * self.bps
                for i in range(len(full_chain) - 1):
                    struct.pack_into("<I", self.data, base + full_chain[i] * 4, full_chain[i + 1] & 0x0FFFFFFF)
                struct.pack_into("<I", self.data, base + full_chain[-1] * 4, 0x0FFFFFFF)
            chain = full_chain
        else:
            # trim chain if longer than needed (link new last to EOC)
            if len(chain) > need and need >= 1:
                last_keep = chain[need - 1]
                fatsz = struct.unpack_from("<I", self.data, 36)[0]
                nfats = self.data[16]
                for fi in range(nfats):
                    base = (struct.unpack_from("<H", self.data, 14)[0] + fi * fatsz) * self.bps
                    struct.pack_into("<I", self.data, base + last_keep * 4, 0x0FFFFFFF)
                chain = chain[:need]
        for idx, c in enumerate(chain):
            chunk = content[idx * self.clus_sz:(idx + 1) * self.clus_sz]
            off = self.data_off + (c - 2) * self.clus_sz
            pad = self.clus_sz - len(chunk)
            self.data[off:off + self.clus_sz] = chunk + (b"\x00" * pad if pad else b"")
        struct.pack_into("<I", self.data, e["off"] + 28, len(content))


def build_local(src_avb: str, new_toml_bytes: bytes, out_avb: str, cache_fat: str | None = None):
    t0 = time.time()
    data = Path(src_avb).read_bytes()
    assert data[:8] == b"ANDROID!"
    ksz, rsz, osver, hsz = struct.unpack_from("<4I", data, 8)
    start = 4096 * max(1, -(-hsz // 4096))
    k = data[start:start + ksz]
    unxn_off, fat_size, count = find_unxn(k)
    prefix = k[:unxn_off]
    # read original FAT (from cache if valid size and matches prefix)
    fat = None
    if cache_fat and Path(cache_fat).exists() and Path(cache_fat).stat().st_size == fat_size:
        fat = Path(cache_fat).read_bytes()
        print(f"using cached FAT ({time.time()-t0:.1f}s)", flush=True)
    if fat is None:
        fat = decode_unxn(k[unxn_off:unxn_off + 64 * 1024 * 1024] if False else extract_unxn_bytes(k, unxn_off))
        if cache_fat:
            Path(cache_fat).write_bytes(fat)
        print(f"decoded original FAT in {time.time()-t0:.1f}s", flush=True)

    # snapshot hashes of important files to prove untouched
    fb = bytearray(fat)
    f32 = Fat32(fb)
    km_before = hashlib.sha256(f32.read_file("EFI/UniXNU/Payloads/kernel.macho")).hexdigest()
    old_toml = f32.read_file("EFI/UniXNU/unixnu.toml")
    print(f"orig unixnu.toml {len(old_toml)} B; new {len(new_toml_bytes)} B", flush=True)

    f32.write_file("EFI/UniXNU/unixnu.toml", new_toml_bytes)
    back = f32.read_file("EFI/UniXNU/unixnu.toml")
    assert back == new_toml_bytes, "FAT readback mismatch!"
    km_after = hashlib.sha256(f32.read_file("EFI/UniXNU/Payloads/kernel.macho")).hexdigest()
    assert km_before == km_after, "kernel.macho changed!"

    enc = encode_unxn(bytes(fb))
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
    with tempfile.TemporaryDirectory(prefix="avb_local_") as td:
        raw_p = Path(td) / "boot_raw.img"
        raw_p.write_bytes(bytes(hdr) + bytes(combined))
        r = subprocess.run([sys.executable, SIGN_PY, "--input", str(raw_p), "--output", out_avb], capture_output=True, text=True, timeout=300)
        if r.returncode != 0:
            raise RuntimeError(f"sign failed: {r.stdout}\n{r.stderr}")
    sz = Path(out_avb).stat().st_size
    sha = hashlib.sha256(Path(out_avb).read_bytes()).hexdigest()
    print(f"LOCAL_AVB_OK out={out_avb} size={sz} sha256={sha} elapsed={time.time()-t0:.1f}s", flush=True)
    return sz, sha


def extract_unxn_bytes(k: bytes, unxn_off: int) -> bytes:
    magic, size, chunk, count = struct.unpack_from("<8sQII", k, unxn_off)
    entries = [struct.unpack_from("<II", k, unxn_off + 24 + 8 * i) for i in range(count)]
    end = max(off + ln for off, ln in entries)
    end = (end + 7) & ~7
    return k[unxn_off:unxn_off + end]


if __name__ == "__main__":
    # CLI: build_local <src_avb> <toml_file> <out_avb> [cache_fat]
    build_local(sys.argv[1], Path(sys.argv[2]).read_bytes(), sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else None)
