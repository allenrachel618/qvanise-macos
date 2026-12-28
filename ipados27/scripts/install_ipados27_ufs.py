#!/usr/bin/env python3
"""Stream iPadOS 27 SHNGROOT v2 root (OS + SystemOS + .vroot) and sparse Data APFS
into the carved 100 GiB tail of QVANISE /dev/block/sda17 (NEVER touching macOS)."""

import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys

MODEL = "QVANISE"
MIB = 1 << 20
SECTOR = 4096

PAD_ROOT = Path(__file__).resolve().parents[2]
IPADOS_ROOT = PAD_ROOT / "ipados27"
sys.path.insert(0, str(PAD_ROOT / "scripts"))
from pad_adt_identity import bound_adb_serial

SERIAL = bound_adb_serial()
LAYOUT_JSON = IPADOS_ROOT / "evidence/storage-layout.json"
IPSW_JSON = IPADOS_ROOT / "evidence/ipados27-ipsw-inputs.json"
POLICY_JSON = IPADOS_ROOT / "evidence/ipados27-root-policies.json"
DATA_APFS = IPADOS_ROOT / "out/storage/ipados27-data.apfs"
RECEIPT_JSON = IPADOS_ROOT / "evidence/ipados27-ufs-install.json"

MACOS_LIMIT_BLOCKS = 66060288   # Exact 252 GiB macOS APFS container boundary
ROOT_OFFSET_BLOCKS = 66060288   # sda17 + 252 GiB (16 GiB ipados27-root)
ROOT_BLOCKS = 4194304           # 16 GiB
DATA_OFFSET_BLOCKS = 70254592   # sda17 + 268 GiB (84 GiB ipados27-data)
DATA_BLOCKS = 22020096          # 84 GiB
SDA17_TOTAL_BYTES = 377957122048

ROOT_OFFSET_MIB = ROOT_OFFSET_BLOCKS * SECTOR // MIB   # 258048
DATA_OFFSET_MIB = DATA_OFFSET_BLOCKS * SECTOR // MIB   # 274432


def require(cond, msg):
    if not cond:
        raise SystemExit(f"FATAL: {msg}")


def adb_cmd(*args):
    return ["adb", "-s", SERIAL, *args]


def root_sh(cmd):
    return 'PATH="$PATH:/debug_ramdisk" su -c ' + shlex.quote("set -e; " + cmd)


def adb_shell(cmd, *, root=False, check=True):
    shell_cmd = root_sh(cmd) if root else cmd
    res = subprocess.run(adb_cmd("shell", shell_cmd), capture_output=True, text=True, check=check)
    return res.stdout.strip()


def adb_exec_out(cmd, *, root=False):
    shell_cmd = root_sh(cmd) if root else cmd
    res = subprocess.run(adb_cmd("exec-out", shell_cmd), capture_output=True, check=True)
    return res.stdout


def verify_tablet_and_macos_boundary():
    state = subprocess.run(adb_cmd("get-state"), capture_output=True, text=True, check=True).stdout.strip()
    require(state == "device", f"bound tablet {SERIAL} not in Android device state ({state!r})")
    serial = adb_shell("getprop ro.serialno")
    model = adb_shell("getprop ro.product.model")
    require(serial == SERIAL and model == MODEL, f"identity mismatch: serial={serial!r} model={model!r}")

    target = adb_shell("readlink -f /dev/block/by-name/unixnu-data", root=True)
    size = int(adb_shell("blockdev --getsize64 /dev/block/sda17", root=True))
    start_512 = int(adb_shell("cat /sys/class/block/sda17/start", root=True))
    holders = adb_shell("ls /sys/class/block/sda17/holders || true", root=True)
    require(target == "/dev/block/sda17", f"unixnu-data resolves to {target!r}")
    require(size == SDA17_TOTAL_BYTES, f"sda17 size {size} != {SDA17_TOTAL_BYTES}")
    require(start_512 == 31511296 * 8, f"sda17 start {start_512} unexpected")
    require(not holders, f"sda17 has active holders: {holders!r}")

    # Verify macOS APFS container superblock at sda17 LBA 0 is exact 252 GiB
    sb = adb_exec_out("dd if=/dev/block/sda17 bs=4096 count=1 status=none", root=True)
    require(len(sb) == 4096 and sb[32:36] == b"NXSB", "sda17 LBA 0 is not macOS APFS NXSB")
    bs = struct.unpack_from("<I", sb, 36)[0]
    cnt = struct.unpack_from("<Q", sb, 40)[0]
    require(bs == 4096 and cnt == MACOS_LIMIT_BLOCKS,
            f"macOS APFS container size mismatch: bs={bs} cnt={cnt} (expected 4096, {MACOS_LIMIT_BLOCKS})")
    print(f"[safety] Verified {MODEL} ({SERIAL}), sda17={size} B, macOS APFS={cnt} blocks (252.00 GiB) untouched.", flush=True)


def device_guard_prefix():
    return (
        f'[ "$(getprop ro.serialno)" = {shlex.quote(SERIAL)} ]; '
        f'[ "$(readlink -f /dev/block/by-name/unixnu-data)" = /dev/block/sda17 ]; '
        f'[ "$(blockdev --getsize64 /dev/block/sda17)" = {SDA17_TOTAL_BYTES} ]; '
    )


def stream_bytes_to_sda17_block(offset_blocks, data):
    require(offset_blocks >= ROOT_OFFSET_BLOCKS, f"REFUSE write below 252 GiB boundary: block {offset_blocks}")
    require(len(data) % SECTOR == 0, f"data length {len(data)} not 4096-byte aligned")
    end_blocks = offset_blocks + len(data) // SECTOR
    require(end_blocks <= ROOT_OFFSET_BLOCKS + ROOT_BLOCKS + DATA_BLOCKS, "write exceeds sda17")
    cmd = root_sh(
        device_guard_prefix()
        + f"dd of=/dev/block/sda17 bs=4096 seek={offset_blocks} conv=notrunc status=none"
    )
    proc = subprocess.Popen(adb_cmd("shell", "-T", cmd), stdin=subprocess.PIPE)
    try:
        proc.stdin.write(data)
        proc.stdin.close()
    except BrokenPipeError:
        pass
    require(proc.wait() == 0, f"dd write failed at block {offset_blocks}")


def stream_file_to_sda17_mib(offset_mib, path, expected_size, expected_sha256=None, label=""):
    require(offset_mib >= ROOT_OFFSET_MIB, f"REFUSE write below 252 GiB boundary: {offset_mib} MiB")
    padded_mib = (expected_size + MIB - 1) // MIB
    require(offset_mib + padded_mib <= DATA_OFFSET_MIB, f"{label} overflows 16 GiB ipados27-root region")
    actual_size = path.stat().st_size
    require(actual_size == expected_size, f"{path}: size {actual_size} != {expected_size}")
    pad_bytes = padded_mib * MIB - actual_size
    print(f"[root] Streaming {label} ({actual_size / (1<<30):.3f} GiB + {pad_bytes} B pad) -> sda17+{offset_mib} MiB ...", flush=True)

    cmd = root_sh(
        device_guard_prefix()
        + f"dd of=/dev/block/sda17 bs=1M seek={offset_mib} conv=notrunc status=none"
    )
    proc = subprocess.Popen(adb_cmd("shell", "-T", cmd), stdin=subprocess.PIPE)
    digest = hashlib.sha256()
    written = 0
    chunk = 4 * MIB
    next_report = 1024 * MIB
    try:
        with path.open("rb") as f:
            while True:
                buf = f.read(chunk)
                if not buf:
                    break
                digest.update(buf)
                proc.stdin.write(buf)
                written += len(buf)
                if written >= next_report:
                    print(f"  {label}: {written / (1<<30):.2f} / {actual_size / (1<<30):.2f} GiB", flush=True)
                    next_report += 1024 * MIB
        if pad_bytes:
            proc.stdin.write(bytes(pad_bytes))
        proc.stdin.close()
    except BrokenPipeError:
        pass
    require(proc.wait() == 0, f"streaming {label} to sda17+{offset_mib} MiB failed")
    require(written == actual_size, f"{label}: wrote {written} != {actual_size}")
    got_sha = digest.hexdigest()
    if expected_sha256 is not None:
        require(got_sha == expected_sha256, f"{label}: sha256 mismatch {got_sha} != {expected_sha256}")
    print(f"[root] Done {label}: sha256={got_sha}", flush=True)
    return digest.digest(), padded_mib


def verify_device_sha256_range(offset_mib, byte_len, expected_hex, label):
    # Note: Android toybox/coreutils dd may not support iflag=count_bytes, so use exact 4096-byte blocks!
    require(byte_len % SECTOR == 0, f"{label} length not 4K-aligned")
    skip_blocks = offset_mib * (MIB // SECTOR)
    count_blocks = byte_len // SECTOR
    # Use bs=1M when exact MiB multiple, else bs=4096 (or head -c)
    if byte_len % MIB == 0:
        cmd = f"dd if=/dev/block/sda17 bs=1M skip={offset_mib} count={byte_len // MIB} status=none | sha256sum"
    else:
        full_mib = (byte_len + MIB - 1) // MIB
        cmd = (
            f"dd if=/dev/block/sda17 bs=1M skip={offset_mib} count={full_mib} status=none "
            f"| head -c {byte_len} | sha256sum"
        )
    out = adb_shell(cmd, root=True)
    got = out.split()[0]
    require(got == expected_hex, f"READBACK MISMATCH for {label}: got {got}, expected {expected_hex}")
    print(f"[verify] {label} on-device SHA-256 readback MATCH: {got}", flush=True)


def install_ipados27_root():
    ipsw = json.loads(IPSW_JSON.read_text())
    pol = json.loads(POLICY_JSON.read_text())
    policy_dir = Path(pol["policy_dir"]).parent

    os_dmg = Path(ipsw["images"]["OS"]["image"])
    sysos_dmg = Path(ipsw["images"]["SystemOS"]["image"])
    os_hashes = policy_dir / "verified-root-OS/hashes.bin"
    sysos_hashes = policy_dir / "verified-root-SystemOS/hashes.bin"

    windows_spec = [
        ("OS", os_dmg, pol["windows"]["OS"]["image_bytes"], pol["windows"]["OS"]["image_sha256"]),
        ("SystemOS", sysos_dmg, pol["windows"]["SystemOS"]["image_bytes"], pol["windows"]["SystemOS"]["image_sha256"]),
    ]
    objects_spec = [
        ("OS.vroot", os_hashes, os_hashes.stat().st_size, None),
        ("SystemOS.vroot", sysos_hashes, sysos_hashes.stat().st_size, None),
    ]

    cursor_bytes = MIB  # 0x000000..0x100000 reserved for SHNGROOT v2 header + zero pad
    win_entries = []
    obj_entries = []

    for name, path, size, exp_sha in windows_spec:
        off_mib = ROOT_OFFSET_MIB + cursor_bytes // MIB
        digest, padded_mib = stream_file_to_sda17_mib(off_mib, path, size, exp_sha, label=name)
        win_entries.append((name, cursor_bytes, size, digest))
        cursor_bytes += padded_mib * MIB

    for name, path, size, exp_sha in objects_spec:
        off_mib = ROOT_OFFSET_MIB + cursor_bytes // MIB
        digest, padded_mib = stream_file_to_sda17_mib(off_mib, path, size, exp_sha, label=name)
        obj_entries.append((name, cursor_bytes, size, digest))
        cursor_bytes += padded_mib * MIB

    total_bytes = cursor_bytes
    require(total_bytes <= ROOT_BLOCKS * SECTOR, f"total SHNGROOT {total_bytes} exceeds 16 GiB")

    # Build SHNGROOT v2 manifest (4096 bytes) + zero pad to 1 MiB
    header = bytearray(4096)
    header[0:8] = b"SHNGROOT"
    struct.pack_into("<IIQ", header, 8, 2, len(win_entries) + len(obj_entries), total_bytes)
    rows = [(e, 512, 1) for e in win_entries] + [(e, 4096, 3) for e in obj_entries]
    for idx, ((name, offset, size, digest), block_size, flags) in enumerate(rows):
        struct.pack_into(
            "<32sQQII32s40s",
            header,
            24 + 128 * idx,
            name.encode("ascii"),
            offset,
            size,
            block_size,
            flags,
            digest,
            bytes(40),
        )
    header[4064:4096] = hashlib.sha256(bytes(header[:4064])).digest()
    manifest_sha = hashlib.sha256(bytes(header)).hexdigest()

    # Write 1 MiB header block (4096B manifest + zeros to 1 MiB)
    header_mib = bytes(header) + bytes(MIB - 4096)
    stream_bytes_to_sda17_block(ROOT_OFFSET_BLOCKS, header_mib)
    adb_shell("sync", root=True)

    # Verify manifest + all 4 entries on device!
    rb_hdr = adb_exec_out(f"dd if=/dev/block/sda17 bs=4096 skip={ROOT_OFFSET_BLOCKS} count=1 status=none", root=True)
    require(rb_hdr == bytes(header), "SHNGROOT v2 manifest readback mismatch!")
    print(f"[verify] SHNGROOT v2 manifest readback MATCH: {manifest_sha} (total={total_bytes / (1<<30):.3f} GiB)", flush=True)

    for (name, offset, size, digest) in [*win_entries, *obj_entries]:
        verify_device_sha256_range(ROOT_OFFSET_MIB + offset // MIB, size, digest.hex(), name)

    return {
        "total_bytes": total_bytes,
        "manifest_sha256": manifest_sha,
        "windows": [{"name": n, "offset": o, "size": s, "sha256": d.hex()} for n, o, s, d in win_entries],
        "objects": [{"name": n, "offset": o, "size": s, "sha256": d.hex()} for n, o, s, d in obj_entries],
    }


def sparse_extents(path):
    """Yield (offset_bytes, length_bytes) 4096-aligned allocated extents of a sparse file."""
    size = path.stat().st_size
    fd = os.open(str(path), os.O_RDONLY)
    extents = []
    try:
        pos = 0
        while pos < size:
            try:
                data_start = os.lseek(fd, pos, os.SEEK_DATA)
            except OSError:
                break
            if data_start >= size:
                break
            try:
                hole_start = os.lseek(fd, data_start, os.SEEK_HOLE)
            except OSError:
                hole_start = size
            s = (data_start // SECTOR) * SECTOR
            e = min(size, ((hole_start + SECTOR - 1) // SECTOR) * SECTOR)
            if extents and s <= extents[-1][0] + extents[-1][1]:
                prev_s, prev_l = extents[-1]
                extents[-1] = (prev_s, max(prev_s + prev_l, e) - prev_s)
            else:
                extents.append((s, e - s))
            pos = e
    finally:
        os.close(fd)
    return extents


def install_ipados27_data():
    require(DATA_APFS.is_file(), f"missing {DATA_APFS}")
    size = DATA_APFS.stat().st_size
    require(size == DATA_BLOCKS * SECTOR, f"ipados27-data.apfs size {size} != {DATA_BLOCKS * SECTOR}")

    # Zero the first 32 MiB of ipados27_data_region first so no stale metadata survives
    print(f"[data] Clearing first 32 MiB of ipados27-data at sda17+{DATA_OFFSET_MIB} MiB ...", flush=True)
    adb_shell(
        device_guard_prefix()
        + f"dd if=/dev/zero of=/dev/block/sda17 bs=1M seek={DATA_OFFSET_MIB} count=32 conv=notrunc status=none",
        root=True,
    )

    extents = sparse_extents(DATA_APFS)
    total_alloc = sum(l for _, l in extents)
    print(f"[data] Writing {len(extents)} sparse extents ({total_alloc / MIB:.2f} MiB allocated of 84 GiB) ...", flush=True)
    with DATA_APFS.open("rb") as f:
        for idx, (off, length) in enumerate(extents):
            f.seek(off)
            remaining = length
            cur = off
            while remaining > 0:
                take = min(remaining, 4 * MIB)
                buf = f.read(take)
                require(len(buf) == take, f"short read on {DATA_APFS} at {cur}")
                stream_bytes_to_sda17_block(DATA_OFFSET_BLOCKS + cur // SECTOR, buf)
                cur += take
                remaining -= take
    adb_shell("sync", root=True)

    # Verify APFS superblock at DATA_OFFSET_BLOCKS
    with DATA_APFS.open("rb") as f:
        expected_sb = f.read(4096)
    actual_sb = adb_exec_out(f"dd if=/dev/block/sda17 bs=4096 skip={DATA_OFFSET_BLOCKS} count=1 status=none", root=True)
    require(actual_sb == expected_sb and actual_sb[32:36] == b"NXSB", "ipados27-data NXSB readback mismatch!")
    apfs_blocks = struct.unpack_from("<Q", actual_sb, 40)[0]
    require(apfs_blocks == DATA_BLOCKS, f"ipados27-data block count {apfs_blocks} != {DATA_BLOCKS}")
    print(f"[verify] ipados27-data NXSB verified at sda17 block {DATA_OFFSET_BLOCKS} ({apfs_blocks} blocks = 84.00 GiB).", flush=True)
    return {"extents": len(extents), "allocated_bytes": total_alloc, "apfs_blocks": apfs_blocks}


def main():
    data_only = "--data-only" in sys.argv[1:]
    verify_tablet_and_macos_boundary()
    if data_only:
        data_info = install_ipados27_data()
        verify_tablet_and_macos_boundary()
        if RECEIPT_JSON.is_file():
            receipt = json.loads(RECEIPT_JSON.read_text())
            receipt["data"] = data_info
            RECEIPT_JSON.write_text(json.dumps(receipt, indent=2) + "\n")
        print(f"SUCCESS: iPadOS 27 data-only updated and verified -> {RECEIPT_JSON}", flush=True)
        return
    root_info = install_ipados27_root()
    data_info = install_ipados27_data()
    verify_tablet_and_macos_boundary()

    receipt = {
        "device": MODEL,
        "serial": SERIAL,
        "target": "/dev/block/sda17",
        "macos_preserved_blocks": MACOS_LIMIT_BLOCKS,
        "ipados27_root_offset_blocks": ROOT_OFFSET_BLOCKS,
        "ipados27_root_blocks": ROOT_BLOCKS,
        "ipados27_data_offset_blocks": DATA_OFFSET_BLOCKS,
        "ipados27_data_blocks": DATA_BLOCKS,
        "root": root_info,
        "data": data_info,
        "readback_verified": True,
    }
    RECEIPT_JSON.write_text(json.dumps(receipt, indent=2) + "\n")
    print(f"SUCCESS: iPadOS 27 root + data installed and verified -> {RECEIPT_JSON}", flush=True)


if __name__ == "__main__":
    main()
