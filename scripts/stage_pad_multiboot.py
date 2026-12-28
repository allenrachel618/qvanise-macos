#!/usr/bin/env python3
"""Stage a unified 1 GiB single-slot multi-OS (macOS + iPadOS + Android) boot.fat for QVANISE."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from build_pad_storage_payload import write_ufs_fat

ANDROID_BOOT_FV_GUID = "8C3E9F4A-7B21-4D58-9E12-6A4F8C3B2D19"
ARM64_IMAGE_MAGIC = 0x644D5241
XNU_FILES = (
    "kernel.macho",
    "kernel.macho.adt",
    "kernel.macho.vroot",
    "kernel.macho.gpuaddon",
    "kernel.macho.trustcache",
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def inventory(root: Path) -> dict[str, str]:
    result = {}
    for p in sorted(root.rglob("*")):
        if p.is_file():
            result[p.relative_to(root).as_posix()] = sha256_file(p)
    return result


def extract_xnu_boot_fat(boot_fat: Path, dest_dir: Path, label: str) -> tuple[str, str]:
    """Extract unixnu.toml args and all 5 XNU payload files from a staged boot.fat."""
    if not boot_fat.is_file():
        raise SystemExit(f"Missing {label} boot.fat: {boot_fat}")
    env = dict(os.environ, MTOOLS_SKIP_CHECK="1", TZ="UTC")
    toml_raw = subprocess.check_output(
        ["mtype", "-i", str(boot_fat), "::/EFI/UniXNU/unixnu.toml"],
        env=env,
        text=True,
    )
    cfg = tomllib.loads(toml_raw)
    xnu_entries = [e for e in cfg.get("entry", []) if e.get("type") == "xnu"]
    if not xnu_entries:
        raise SystemExit(f"No xnu entry found in {boot_fat} unixnu.toml")
    entry = xnu_entries[0]
    src_kernel_rel = entry["path"].lstrip("/").replace("\\", "/")
    src_dir_rel = str(Path(src_kernel_rel).parent).rstrip(".")
    src_prefix = "::/EFI/UniXNU/" + (src_dir_rel + "/" if src_dir_rel else "")
    base_name = Path(src_kernel_rel).name

    dest_dir.mkdir(parents=True, exist_ok=True)
    for name in XNU_FILES:
        src_name = name.replace("kernel.macho", base_name, 1)
        out_file = dest_dir / name
        subprocess.run(
            ["mcopy", "-i", str(boot_fat), src_prefix + src_name, str(out_file)],
            env=env,
            check=True,
        )
    return entry.get("title", label), entry["args"]


def extract_android_kernel(source: Path, dest_image: Path) -> dict:
    """Extract raw ARM64 Linux Image from an Android boot.img v3/v4 or raw Image."""
    if not source.is_file():
        raise SystemExit(f"Missing Android kernel/boot image: {source}")
    raw = source.read_bytes()
    kind = "raw-image"
    kernel = raw
    if len(raw) > 4096 + 64 and raw[:8] == b"ANDROID!":
        ksize, rsize, osver, hsize = struct.unpack_from("<4I", raw, 8)
        hver = struct.unpack_from("<I", raw, 40)[0]
        if hver not in (3, 4):
            raise SystemExit(f"Unsupported Android boot header version {hver} in {source}")
        if ksize < 64 or 4096 + ksize > len(raw):
            raise SystemExit(f"Invalid Android boot kernel_size={ksize} in {source}")
        kernel = raw[4096 : 4096 + ksize]
        kind = f"android-bootimg-v{hver}"
    if len(kernel) < 64:
        raise SystemExit(f"Android kernel too small ({len(kernel)} bytes)")
    magic = struct.unpack_from("<I", kernel, 0x38)[0]
    if magic != ARM64_IMAGE_MAGIC:
        raise SystemExit(f"Android kernel does not have ARM64 Image magic (got {magic:#010x}); compressed kernels must be decompressed first")
    text_offset, image_size, flags = struct.unpack_from("<QQQ", kernel, 0x08)
    dest_image.parent.mkdir(parents=True, exist_ok=True)
    dest_image.write_bytes(kernel)
    return {
        "source": str(source),
        "source_kind": kind,
        "source_sha256": sha256_file(source),
        "image_bytes": len(kernel),
        "image_sha256": sha256_file(dest_image),
        "text_offset": text_offset,
        "declared_image_size": image_size,
        "flags": flags,
    }


def toml_escape(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def build_unixnu_toml(
    macos_title: str,
    macos_args: str,
    ipados_title: str,
    ipados_args: str,
    android_title: str,
    default_id: str,
    timeout: int,
    theme: str,
) -> str:
    lines = [
        "version = 1",
        "",
        "[boot]",
        f"timeout = {timeout}",
        f'default = "{toml_escape(default_id)}"',
        "rotate = 0",
        "",
        "[ui]",
        'title = "OnePlus Pad Pro"',
        f'theme = "{toml_escape(theme)}"',
        "",
        "[kits]",
        "autoload = false",
        "",
        "[[entry]]",
        'id = "macos"',
        f'title = "{toml_escape(macos_title)}"',
        'type = "xnu"',
        'path = "Payloads/macos/kernel.macho"',
        f'args = "{toml_escape(macos_args)}"',
        "",
        "[[entry]]",
        'id = "ipados"',
        f'title = "{toml_escape(ipados_title)}"',
        'type = "xnu"',
        'path = "Payloads/ipados/kernel.macho"',
        f'args = "{toml_escape(ipados_args)}"',
        "",
        "[[entry]]",
        'id = "android"',
        f'title = "{toml_escape(android_title)}"',
        'type = "efi"',
        f'path = "fv:{ANDROID_BOOT_FV_GUID}"',
        'args = "Payloads/android/Image"',
        "",
        "[[entry]]",
        'id = "shutdown"',
        'title = "Shut Down"',
        'type = "action"',
        'action = "shutdown"',
        "",
        "[[entry]]",
        'id = "reset"',
        'title = "Restart"',
        'type = "action"',
        'action = "reset"',
        "",
    ]
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--macos-boot",
        type=Path,
        default=ROOT / "out/power-caihong/v559/boot.fat",
        help="Path to staged macOS boot.fat",
    )
    ap.add_argument(
        "--ipados-boot",
        type=Path,
        default=ROOT / "ipados27/out/v014-resident/boot.fat",
        help="Path to staged iPadOS boot.fat",
    )
    ap.add_argument(
        "--android-boot",
        type=Path,
        default=ROOT / "out/multiboot/stock-boot-a.img",
        help="Path to stock Android boot_a.img or raw ARM64 Linux Image",
    )
    ap.add_argument("--macos-title", default="macOS")
    ap.add_argument("--ipados-title", default="iPadOS")
    ap.add_argument("--android-title", default="Android")
    ap.add_argument("--default", choices=("macos", "ipados", "android"), default="macos")
    ap.add_argument("--timeout", type=int, default=5)
    ap.add_argument("--theme", choices=("apple", "oc-like", "default"), default="apple")
    ap.add_argument(
        "--output",
        type=Path,
        default=ROOT / "out/multiboot/boot.fat",
        help="Output 1 GiB boot.fat path",
    )
    args = ap.parse_args()

    out_fat = args.output.resolve()
    out_dir = out_fat.parent
    out_dir.mkdir(parents=True, exist_ok=True)
    token = secrets.randbits(64) or 1

    with tempfile.TemporaryDirectory(dir=out_dir, prefix=".multiboot-stage-") as tmp:
        stage = Path(tmp) / "stage"
        readback = Path(tmp) / "readback"
        unixnu_dir = stage / "EFI/UniXNU"
        payloads = unixnu_dir / "Payloads"
        payloads.mkdir(parents=True)
        readback.mkdir()

        _, macos_args = extract_xnu_boot_fat(args.macos_boot, payloads / "macos", "macOS")
        _, ipados_args = extract_xnu_boot_fat(args.ipados_boot, payloads / "ipados", "iPadOS")
        android_info = extract_android_kernel(args.android_boot, payloads / "android/Image")

        toml_text = build_unixnu_toml(
            args.macos_title,
            macos_args,
            args.ipados_title,
            ipados_args,
            args.android_title,
            args.default,
            args.timeout,
            args.theme,
        )
        # Validate generated TOML before writing to FAT
        parsed = tomllib.loads(toml_text)
        assert parsed["boot"]["default"] == args.default
        assert parsed["boot"]["timeout"] == args.timeout
        (unixnu_dir / "unixnu.toml").write_text(toml_text, encoding="utf-8")

        expected_files = inventory(stage)
        write_ufs_fat(stage, out_fat, "UNIXNUPAD", 1024, trace_token=token)

        if out_fat.stat().st_size != 1024 << 20:
            raise SystemExit(f"Unexpected boot.fat size: {out_fat.stat().st_size}")

        env = dict(os.environ, MTOOLS_SKIP_CHECK="1", TZ="UTC")
        subprocess.run(["mcopy", "-s", "-i", str(out_fat), "::/EFI", str(readback)], env=env, check=True)
        actual_files = inventory(readback)
        if actual_files != expected_files:
            raise SystemExit("boot.fat readback verification mismatch!")

    fat_sha = sha256_file(out_fat)
    manifest = {
        "boot_fat": str(out_fat),
        "boot_fat_bytes": out_fat.stat().st_size,
        "boot_fat_sha256": fat_sha,
        "trace_token": f"{token:#018x}",
        "default": args.default,
        "timeout": args.timeout,
        "theme": args.theme,
        "macos_source": str(args.macos_boot),
        "ipados_source": str(args.ipados_boot),
        "android": android_info,
        "files": expected_files,
    }
    manifest_path = out_dir / "multiboot-manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    # Also write payload-build.json compatible with pad_remote_boot.py / verified_boot_image()
    payload_build = {
        "payload": {
            "ufs_fat_image": str(out_fat),
            "ufs_fat_sha256": fat_sha,
            "ufs_fat_bytes": out_fat.stat().st_size,
            "multiboot": True,
        }
    }
    (out_dir / "payload-build.json").write_text(json.dumps(payload_build, indent=2) + "\n", encoding="utf-8")

    print(f"Staged unified 3-OS boot.fat: {out_fat} ({out_fat.stat().st_size} bytes)")
    print(f"SHA-256: {fat_sha}")
    print(f"Entries: macOS ({args.macos_title}), iPadOS ({args.ipados_title}), Android ({args.android_title})")
    print(f"Default: {args.default}, Timeout: {args.timeout}s, Theme: {args.theme}")


if __name__ == "__main__":
    main()
