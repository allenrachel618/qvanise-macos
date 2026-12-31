#!/usr/bin/env python3
"""Wrap an uncompressed NT01 v4 boot.img with text_off=0, sigsz=0, and self-signed AVB0/AVBf.

Why this is required on nubia Pad Pro (NT01 / SM8650):
  1. Stock vbmeta_b carries a CHAIN descriptor for `boot` (ridx=3).
     LoadImageAndAuthVB2 tolerates AvbSlotVerify result <= 5 (including
     ERROR_PUBLIC_KEY_REJECTED = 5) when unlocked, but hard-fails result 6
     (ERROR_INVALID_METADATA) when no AVBf footer / AVB0 struct is present.
  2. Stock abl_a expects an uncompressed ARM64 Image with text_off=0 and
     signature_size=0 in the v4 header. BootShim is PC-relative and ignores
     text_off while copying SILICIUM_UEFI.fd to 0xA7100000.

Supports Python `cryptography` when installed, with an `openssl` CLI fallback.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

BOOT_PART_BYTES = 0x6000000  # 100,663,296 B (96 MiB)
AVB_AUTH_SIZE = 576          # pad64(32 + 512)
AVB_ROLLBACK_INDEX = 1740787200
AVB_OS_VERSION = b"14"
AVB_SECURITY_PATCH = b"2025-03-01"
SHA256_DIGESTINFO_PREFIX = bytes.fromhex("3031300d060960864801650304020105000420")


def pad8(data: bytes) -> bytes:
    rem = len(data) % 8
    return data if rem == 0 else data + bytes(8 - rem)


def pad64(data: bytes) -> bytes:
    rem = len(data) % 64
    return data if rem == 0 else data + bytes(64 - rem)


def build_base_v4_image(src: Path) -> bytes:
    data = src.read_bytes()
    if data[:8] != b"ANDROID!":
        raise SystemExit(f"{src}: missing ANDROID! magic")
    ksz, rsz, osver, hsz = struct.unpack_from("<4I", data, 8)
    hv = struct.unpack_from("<I", data, 40)[0]
    if hv != 4:
        raise SystemExit(f"{src}: expected header_version=4, got {hv}")
    if rsz != 0:
        raise SystemExit(f"{src}: expected empty ramdisk_size for v4 embedded payload, got {rsz}")
    start = 4096 * max(1, -(-hsz // 4096))
    kernel = data[start : start + ksz]
    if len(kernel) != ksz:
        raise SystemExit(f"{src}: truncated kernel segment ({len(kernel)} != {ksz})")
    if kernel[:2] == b"\x1f\x8b":
        raise SystemExit(f"{src}: kernel is gzip-compressed; set kernel_compression=\"none\" first")
    if len(kernel) < 64 or kernel[56:60] != b"ARM\x64":
        raise SystemExit(f"{src}: uncompressed kernel is missing ARM64 magic (ARMd) at +56")

    raw = bytearray(kernel)
    old_text_off = struct.unpack_from("<Q", raw, 8)[0]
    struct.pack_into("<Q", raw, 8, 0)
    print(f"ARM64 kernel: size={len(raw)} (0x{len(raw):x}), text_off=0x{old_text_off:x}->0x0")

    hdr = bytearray(4096)
    hdr[0:8] = b"ANDROID!"
    struct.pack_into("<4I", hdr, 8, len(raw), 0, osver, 1584)
    struct.pack_into("<I", hdr, 40, 4)
    struct.pack_into("<I", hdr, 1580, 0)  # signature_size = 0

    aligned_len = (len(raw) + 4095) & ~4095
    return bytes(hdr) + bytes(raw) + bytes(aligned_len - len(raw))


def prop_desc(key: bytes, val: bytes) -> bytes:
    body = pad8(struct.pack(">QQ", len(key), len(val)) + key + b"\x00" + val + b"\x00")
    return struct.pack(">QQ", 0, len(body)) + body


def sign_avb_image(img: bytes, part_bytes: int) -> bytes:
    if len(img) % 4096 != 0:
        raise SystemExit(f"Base image length 0x{len(img):x} is not 4096-byte aligned")

    salt = os.urandom(32)
    pname = b"boot"
    digest = hashlib.sha256(salt + img).digest()
    hash_body = pad8(
        struct.pack(
            ">Q32sIIII60s",
            len(img),
            b"sha256".ljust(32, b"\x00"),
            len(pname),
            len(salt),
            len(digest),
            0,
            b"\x00" * 60,
        )
        + pname
        + salt
        + digest
    )
    hash_desc = struct.pack(">QQ", 2, len(hash_body)) + hash_body
    descs = (
        hash_desc
        + prop_desc(b"com.android.build.boot.os_version", AVB_OS_VERSION)
        + prop_desc(b"com.android.build.boot.security_patch", AVB_SECURITY_PATCH)
    )

    n, sig = _sign_with_avb_header(descs)
    n0inv = (-(pow(n, -1, 1 << 32))) & 0xFFFFFFFF
    rr = pow(2, 4096 * 2, n)
    pk_blob = struct.pack(">II", 4096, n0inv) + n.to_bytes(512, "big") + rr.to_bytes(512, "big")
    aux = pad64(descs + pk_blob)
    hdr = _build_vbmeta_header(len(aux), len(descs), len(descs), len(pk_blob))
    hdr_aux_hash = hashlib.sha256(hdr + aux).digest()
    auth = pad64(hdr_aux_hash + sig)
    vbmeta = hdr + auth + aux
    if len(vbmeta) % 64 != 0:
        raise SystemExit("VBMeta is not 64-byte aligned")

    if len(img) + len(vbmeta) + 64 > part_bytes:
        raise SystemExit(
            f"Image ({len(img)}) + VBMeta ({len(vbmeta)}) + footer (64) exceeds partition size {part_bytes}"
        )
    footer = struct.pack(">4sIIQQQ28s", b"AVBf", 1, 0, len(img), len(img), len(vbmeta), b"\x00" * 28)
    gap = part_bytes - len(img) - len(vbmeta) - 64
    return img + vbmeta + bytes(gap) + footer


def _build_vbmeta_header(aux_sz: int, desc_sz: int, pk_off: int, pk_sz: int) -> bytes:
    prefix = struct.pack(
        ">4sIIQQIQQQQQQQQQQQII",
        b"AVB0",
        1, 0,
        AVB_AUTH_SIZE,
        aux_sz,
        2,              # SHA256_RSA4096
        0, 32,          # hash offset, size
        32, 512,        # signature offset, size
        pk_off, pk_sz,  # public key offset, size
        pk_off + pk_sz, 0,
        0, desc_sz,     # descriptors offset, size
        AVB_ROLLBACK_INDEX,
        0,              # flags = 0 (required for chained vbmeta)
        0,              # rollback_index_location
    )
    return prefix + b"avbtool 1.3.0".ljust(48, b"\x00") + bytes(80)


def _sign_with_avb_header(descs: bytes) -> tuple[int, bytes]:
    try:
        from cryptography.hazmat.primitives import hashes
        from cryptography.hazmat.primitives.asymmetric import padding, rsa

        priv = rsa.generate_private_key(public_exponent=65537, key_size=4096)
        n = priv.public_key().public_numbers().n
        n0inv = (-(pow(n, -1, 1 << 32))) & 0xFFFFFFFF
        rr = pow(2, 4096 * 2, n)
        pk_blob = struct.pack(">II", 4096, n0inv) + n.to_bytes(512, "big") + rr.to_bytes(512, "big")
        aux = pad64(descs + pk_blob)
        hdr = _build_vbmeta_header(len(aux), len(descs), len(descs), len(pk_blob))
        sig = priv.sign(hdr + aux, padding.PKCS1v15(), hashes.SHA256())
        return n, sig
    except ImportError:
        pass

    openssl = shutil.which("openssl")
    if not openssl:
        raise RuntimeError("Neither Python `cryptography` nor `openssl` CLI is available")

    with tempfile.TemporaryDirectory(prefix="nt01-avb-") as td:
        tmp = Path(td)
        key_pem = tmp / "key.pem"
        msg_bin = tmp / "msg.bin"
        sig_bin = tmp / "sig.bin"
        subprocess.run([openssl, "genrsa", "-out", str(key_pem), "4096"], check=True, capture_output=True)
        mod_out = subprocess.run(
            [openssl, "rsa", "-in", str(key_pem), "-noout", "-modulus"],
            check=True,
            capture_output=True,
            text=True,
        ).stdout.strip()
        m = re.fullmatch(r"Modulus=([0-9A-Fa-f]+)", mod_out)
        if not m:
            raise RuntimeError(f"Could not parse openssl modulus output: {mod_out!r}")
        n = int(m.group(1), 16)
        n0inv = (-(pow(n, -1, 1 << 32))) & 0xFFFFFFFF
        rr = pow(2, 4096 * 2, n)
        pk_blob = struct.pack(">II", 4096, n0inv) + n.to_bytes(512, "big") + rr.to_bytes(512, "big")
        aux = pad64(descs + pk_blob)
        hdr = _build_vbmeta_header(len(aux), len(descs), len(descs), len(pk_blob))
        msg_bin.write_bytes(hdr + aux)
        subprocess.run(
            [openssl, "dgst", "-sha256", "-sign", str(key_pem), "-out", str(sig_bin), str(msg_bin)],
            check=True,
            capture_output=True,
        )
        return n, sig_bin.read_bytes()


def verify_avb_image(path: Path, part_bytes: int) -> None:
    size = path.stat().st_size
    if size != part_bytes:
        raise SystemExit(f"Verify failed: size {size} != {part_bytes}")
    with path.open("rb") as f:
        boot_hdr = f.read(4096)
        if boot_hdr[:8] != b"ANDROID!":
            raise SystemExit("Verify failed: missing ANDROID! magic")
        ksz, rsz, _osv, hsz = struct.unpack_from("<4I", boot_hdr, 8)
        hv = struct.unpack_from("<I", boot_hdr, 40)[0]
        sigsz = struct.unpack_from("<I", boot_hdr, 1580)[0]
        if hv != 4 or rsz != 0 or hsz != 1584 or sigsz != 0:
            raise SystemExit(f"Verify failed: unexpected v4 header hv={hv} rsz={rsz} hsz={hsz} sigsz={sigsz}")
        k_hdr = f.read(64)
        text_off = struct.unpack_from("<Q", k_hdr, 8)[0]
        if text_off != 0 or k_hdr[56:60] != b"ARM\x64":
            raise SystemExit(f"Verify failed: bad ARM64 header text_off=0x{text_off:x} magic={k_hdr[56:60]!r}")

        f.seek(-64, 2)
        ftr = f.read(64)
        fm, fmaj, fmin, orig_sz, vbm_off, vbm_sz = struct.unpack_from(">4sIIQQQ", ftr, 0)
        if fm != b"AVBf" or (fmaj, fmin) != (1, 0) or orig_sz != vbm_off:
            raise SystemExit(f"Verify failed: bad AVBf footer {fm!r} v{fmaj}.{fmin}")
        f.seek(vbm_off)
        bv = f.read(vbm_sz)
        vhdr = bv[:256]
        (
            vm, rmaj, rmin, vauth_sz, vaux_sz, valg, vhoff, vhsz, vsoff, vssz,
            vpkoff, vpksz, _vpkmoff, _vpkmsz, vdoff, vdsz, vridx, vflags, vrloc,
        ) = struct.unpack_from(">4sIIQQIQQQQQQQQQQQII", vhdr, 0)
        if (vm, rmaj, rmin, valg, vflags, vridx, vrloc) != (b"AVB0", 1, 0, 2, 0, AVB_ROLLBACK_INDEX, 0):
            raise SystemExit("Verify failed: bad AVB0 header fields")
        if len(bv) != 256 + vauth_sz + vaux_sz:
            raise SystemExit("Verify failed: vbmeta size mismatch")
        vauth = bv[256 : 256 + vauth_sz]
        vaux = bv[256 + vauth_sz :]
        calc_h = hashlib.sha256(vhdr + vaux).digest()
        if calc_h != vauth[vhoff : vhoff + vhsz]:
            raise SystemExit("Verify failed: hdr+aux SHA-256 mismatch")

        vpk = vaux[vpkoff : vpkoff + vpksz]
        kbits, vn0inv = struct.unpack_from(">II", vpk, 0)
        vn = int.from_bytes(vpk[8 : 8 + 512], "big")
        vrr = int.from_bytes(vpk[8 + 512 : 8 + 1024], "big")
        if kbits != 4096 or vn0inv != ((-(pow(vn, -1, 1 << 32))) & 0xFFFFFFFF) or vrr != pow(2, 8192, vn):
            raise SystemExit("Verify failed: RSA public key header mismatch")

        dec = pow(int.from_bytes(vauth[vsoff : vsoff + vssz], "big"), 65537, vn).to_bytes(512, "big")
        if dec[:2] != b"\x00\x01" or not dec.endswith(SHA256_DIGESTINFO_PREFIX + calc_h):
            raise SystemExit("Verify failed: RSA PKCS#1 v1.5 signature mismatch")

        dp = vdoff
        dend = vdoff + vdsz
        hash_ok = False
        props: dict[bytes, bytes] = {}
        while dp < dend:
            tag, nb = struct.unpack_from(">QQ", vaux, dp)
            body = vaux[dp + 16 : dp + 16 + nb]
            if tag == 2:
                isz, halg, plen, slen, dlen, dflags = struct.unpack_from(">Q32sIIII", body, 0)
                pn = body[116 : 116 + plen]
                st = body[116 + plen : 116 + plen + slen]
                dg = body[116 + plen + slen : 116 + plen + slen + dlen]
                f.seek(0)
                if pn != b"boot" or isz != orig_sz or halg.rstrip(b"\x00") != b"sha256" or dflags != 0:
                    raise SystemExit("Verify failed: unexpected HashDescriptor fields")
                if hashlib.sha256(st + f.read(isz)).digest() != dg:
                    raise SystemExit("Verify failed: boot HashDescriptor digest mismatch")
                hash_ok = True
            elif tag == 0:
                kl, vl = struct.unpack_from(">QQ", body, 0)
                props[body[16 : 16 + kl]] = body[16 + kl + 1 : 16 + kl + 1 + vl]
            dp += 16 + nb
        if not hash_ok or dp != dend:
            raise SystemExit("Verify failed: missing HashDescriptor or misaligned descriptors")
        if props.get(b"com.android.build.boot.os_version") != AVB_OS_VERSION or props.get(b"com.android.build.boot.security_patch") != AVB_SECURITY_PATCH:
            raise SystemExit(f"Verify failed: unexpected build properties: {props!r}")

        f.seek(0)
        sha = hashlib.sha256()
        while chunk := f.read(1024 * 1024):
            sha.update(chunk)
    print(f"Verified AVB boot image: {path} ({size} B, sha256={sha.hexdigest()}, orig_sz=0x{orig_sz:x}, ksz=0x{ksz:x})")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--input", type=Path, required=True, help="Uncompressed Android boot v4 image")
    parser.add_argument("--output", type=Path, required=True, help="Output 96 MiB AVB-signed boot image")
    parser.add_argument("--partition-bytes", type=int, default=BOOT_PART_BYTES, help="Target boot partition size")
    args = parser.parse_args()

    base_img = build_base_v4_image(args.input)
    signed = sign_avb_image(base_img, args.partition_bytes)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.output.with_suffix(args.output.suffix + ".tmp")
    tmp.write_bytes(signed)
    verify_avb_image(tmp, args.partition_bytes)
    tmp.replace(args.output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
