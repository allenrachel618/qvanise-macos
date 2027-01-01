#!/usr/bin/env python3
"""Reproducible NT01 macOS 27.3 kernel build (macOS host / GitHub Actions).

Runs a clean UniXNU `build kernel` for the NT01 device repository:

  bootstrap pass (compile records) -> archives 01..11 -> libNt01Bt.a ->
  final XNU link with -force_load libNt01Bt.a -> prelink (XnuPrelink against
  the stock 26C5035r kernelcache fetched by HTTP range from Apple's IPSW).

All firmware blobs required by the drivers are read from firmware/nt01/ in
this repository, so the build needs no secrets and no private files.
Outputs out/kernel.macho, out/kernel.macho.gz and out/kernel.sha256.
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--unixnu", required=True, help="UniXNU core checkout")
    ap.add_argument("--device", default=str(Path(__file__).resolve().parents[1]))
    ap.add_argument("--out", default=None)
    a = ap.parse_args()

    unixnu = Path(a.unixnu).resolve()
    device = Path(a.device).resolve()
    out = Path(a.out).resolve() if a.out else device / "out"
    out.mkdir(parents=True, exist_ok=True)

    for tool in ("/opt/homebrew/opt/llvm/bin", "/opt/homebrew/opt/lld/bin", "/opt/homebrew/bin"):
        if Path(tool).is_dir():
            os.environ["PATH"] = f"{tool}:{os.environ.get('PATH', '')}"
    sdk = subprocess.check_output(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"], text=True).strip()
    os.environ["SDKROOT"] = sdk
    os.environ["UNIXNU_DEVICE"] = str(device)
    os.environ["UNIXNU_PAGE_SIZE"] = "16384"
    os.environ["UNIXNU_IPSW_BUILD"] = "26C5035r"
    os.environ["UNIXNU_XNU_TARGET"] = "macosx"
    os.environ["NT01_TOUCH_FW_PATH"] = str(device / "firmware/nt01/novatek_ts_fw.bin")
    os.environ["NT01_GPU_FW_DIR"] = str(device / "firmware/nt01/gpu")
    os.environ["ZERO_AR_DATE"] = "1"

    sys.path.insert(0, str(unixnu / "scripts"))
    from unixnu import cli, kernel, feeds  # noqa: E402

    feeds.update_submodules = lambda ctx: None

    orig_run = kernel.run
    orig_build_archives = kernel.build_archives
    orig_prelink = kernel.prelink
    saved = {"ctx": None, "bt": None}

    def build_bt(tree: Path) -> Path:
        if saved["bt"] is None:
            bt_out = out / "bt"
            cmd = [
                sys.executable, str(device / "scripts/build-nt01-bt.py"),
                "--unixnu-tree", str(tree), "--device", str(device),
                "--out", str(bt_out), "--sdkroot", sdk,
            ]
            print("[ci-kernel] building libNt01Bt.a ...", flush=True)
            r = subprocess.run(cmd, capture_output=True, text=True)
            sys.stdout.write(r.stdout[-4000:])
            if r.returncode != 0:
                sys.stderr.write(r.stderr[-4000:])
                raise SystemExit("build-nt01-bt.py failed")
            lib = bt_out / "libNt01Bt.a"
            if not lib.is_file():
                raise SystemExit("libNt01Bt.a was not produced")
            saved["bt"] = lib
        return saved["bt"]

    def filtered_run(parts, *args, **kwargs):
        log_file = kwargs.get("log_file")
        lname = Path(log_file).name if log_file is not None else ""
        if lname == "kernel.log":
            tree = Path(kwargs.get("cwd") or os.getcwd())
            lib = build_bt(tree)
            env = dict(kwargs.get("env") or os.environ)
            extra = env.get("XNU_EXTRA_LD_ARCHIVES", "")
            env["XNU_EXTRA_LD_ARCHIVES"] = (extra + f" -Wl,-force_load,{lib}").strip()
            # Force a link against our archives even if a cached native kernel exists.
            ctx = saved["ctx"]
            if ctx is not None:
                rel = ctx.board.get("kernel", {}).get("prelink", {}).get("kernel")
                if rel:
                    native = tree / rel
                    if native.is_file():
                        native.unlink()
            kwargs["env"] = env
            print(f"[ci-kernel] XNU_EXTRA_LD_ARCHIVES={env['XNU_EXTRA_LD_ARCHIVES']}", flush=True)
        return orig_run(parts, *args, **kwargs)

    def wrapped_build_archives(ctx, env):
        saved["ctx"] = ctx
        return orig_build_archives(ctx, env)

    def wrapped_prelink(ctx, adreno_abi=None):
        spec = ctx.board.get("kernel", {}).get("prelink")
        if spec is not None:
            roots = spec.setdefault("roots", [])
            for extra in ("com.apple.driver.IOBluetoothHIDDriver",):
                if extra not in roots:
                    roots.append(extra)
                    print(f"[ci-kernel] prelink root += {extra}", flush=True)
        return orig_prelink(ctx, adreno_abi)

    kernel.run = filtered_run
    kernel.build_archives = wrapped_build_archives
    kernel.prelink = wrapped_prelink

    cli.main(["build", "kernel", "-D", str(device)])

    candidates = sorted(
        (unixnu / "out" / "nt01").glob("macos-*/**/kernel/kernel.macho"),
        key=lambda p: p.stat().st_mtime,
    )
    if not candidates:
        raise SystemExit("kernel.macho not found under UniXNU/out")
    km = candidates[-1]
    dst = out / "kernel.macho"
    shutil.copyfile(km, dst)
    gz = out / "kernel.macho.gz"
    with open(dst, "rb") as src, gzip.open(gz, "wb", compresslevel=6) as fp:
        shutil.copyfileobj(src, fp)
    raw_sha = hashlib.sha256(dst.read_bytes()).hexdigest()
    gz_sha = hashlib.sha256(gz.read_bytes()).hexdigest()
    (out / "kernel.sha256").write_text(f"{raw_sha}  kernel.macho\n{gz_sha}  kernel.macho.gz\n", encoding="utf-8")
    data = dst.read_bytes()
    for token in (b"nt01_dp_diag", b"nt01_dpu_diag", b"cu.BLTH", b"NT01 bluetooth", b"pad-dp: ready"):
        if data.find(token) < 0:
            raise SystemExit(f"kernel is missing expected symbol string: {token!r}")
    print(f"KERNEL_RAW {len(data)} {raw_sha}")
    print(f"KERNEL_GZ {gz.stat().st_size} {gz_sha}")
    print("CI_KERNEL_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
