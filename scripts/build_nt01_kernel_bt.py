#!/usr/bin/env python3
"""Official tail kernel build on Mac: rebuild archive-11 (with updated NT01 BT probe),
link libNt01Bt.a into XNU, apply H4 PAC guard if clean, and official prelink with
IOBluetoothHIDDriver root. Reuses unchanged prebuilt core archives.
"""
import os
import subprocess
import sys
import tarfile
from pathlib import Path

os.environ["PATH"] = "/Users/chuzu/.qvanise-bin:/opt/homebrew/bin:" + os.environ.get("PATH", "")
FW = Path.home() / "nt01-ref-work/fw/novatek_ts_fw.bin"
assert FW.is_file() and FW.stat().st_size == 245760
os.environ["NT01_TOUCH_FW_PATH"] = str(FW)

ROOT = Path.home() / "nt01-ref-work/src/unixnu"
DEVICE = Path.home() / "nt01-ref-work/src/nt01-device"
sys.path.insert(0, str(ROOT / "scripts"))

from unixnu import cli, kernel, feeds  # noqa: E402

feeds.update_submodules = lambda ctx: None

IPHONE_SDK = subprocess.check_output(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"], text=True).strip()
orig_run = kernel.run
orig_build_archives = kernel.build_archives
orig_prelink = kernel.prelink
IN_ARCHIVES = [False]
SAVED_CTX = {}

# Extract H4 PAC guard patch text from caihong tarball on Mac
patch_text = None
cai_tgz = Path.home() / "nt01-ref-work/bt-port/caihong.tar.gz"
with tarfile.open(cai_tgz) as tf:
    for m in tf.getmembers():
        if m.name.endswith("patches/xnu/upstream-macos-bt-h4-prestop-pac-guard.patch"):
            patch_text = tf.extractfile(m).read()
            break
patch_file = Path.home() / "nt01-ref-work/bt-port/h4-pac-guard.patch"
if patch_text:
    patch_file.write_bytes(patch_text)

lib_a = Path.home() / "nt01-ref-work/bt-port/libNt01Bt.a"
assert lib_a.is_file()


def filtered_run(parts, *args, **kwargs):
    s = " ".join(str(p) for p in parts)
    lf = kwargs.get("log_file")
    lname = Path(lf).name if lf is not None else ""

    if IN_ARCHIVES[0] and lname != "archive-11-build-nt01-drivers-27.log":
        print(f"[tail-build] reuse prebuilt {lname}", flush=True)
        return b""

    if "prepare-storage-headers.py" in s:
        return b""

    if lname == "archive-11-build-nt01-drivers-27.log":
        env = dict(kwargs.get("env") or os.environ)
        env["SDKROOT"] = IPHONE_SDK
        env["NT01_TOUCH_FW_PATH"] = str(FW)
        env["PATH"] = "/Users/chuzu/.qvanise-bin:/opt/homebrew/bin:" + env.get("PATH", "")
        kwargs["env"] = env

    if lname == "kernel.log":
        tree = Path(kwargs.get("cwd") or os.getcwd())
        rev = subprocess.check_output(["git", "-C", str(tree / "refer/xnu"), "rev-parse", "HEAD"], text=True).strip()
        env = dict(kwargs.get("env") or os.environ)
        env["UNIXNU_XNU_COMMIT"] = rev
        env["PATH"] = "/Users/chuzu/.qvanise-bin:/opt/homebrew/bin:" + env.get("PATH", "")
        prev_extra = env.get("XNU_EXTRA_LD_ARCHIVES", "")
        env["XNU_EXTRA_LD_ARCHIVES"] = (prev_extra + f" -Wl,-force_load,{lib_a}").strip()
        kwargs["env"] = env

        # Apply H4 PAC guard to xnu-work if clean and not already applied
        xw = tree / ".cache/xnu-work"
        if patch_file.is_file():
            rev1 = subprocess.run(["git", "-C", str(xw), "apply", "--reverse", "--check", str(patch_file)], capture_output=True)
            if rev1.returncode == 0:
                print("[tail-build] h4 PAC guard already applied", flush=True)
            else:
                chk = subprocess.run(["git", "-C", str(xw), "apply", "--check", str(patch_file)], capture_output=True, text=True)
                if chk.returncode == 0:
                    ap = subprocess.run(["git", "-C", str(xw), "apply", str(patch_file)], capture_output=True, text=True)
                    print(f"[tail-build] applied h4 PAC guard rc={ap.returncode}", flush=True)
                else:
                    print(f"[tail-build] h4 PAC guard NOT applicable, skipping guard: {chk.stderr[:300]}", flush=True)

        # Force XNU native kernel relink so our force_load archive is definitely linked
        ctx = SAVED_CTX.get("ctx")
        if ctx is not None:
            rel = ctx.board["kernel"]["prelink"].get("kernel")
            if rel:
                nk = ctx.tree / rel
                if nk.is_file():
                    nk.unlink()
                    print(f"[tail-build] removed old native kernel {nk} to force relink", flush=True)
        print(f"[tail-build] XNU_EXTRA_LD_ARCHIVES={env['XNU_EXTRA_LD_ARCHIVES']}", flush=True)

    return orig_run(parts, *args, **kwargs)


def filtered_build_archives(ctx, env):
    SAVED_CTX["ctx"] = ctx
    IN_ARCHIVES[0] = True
    try:
        orig_build_archives(ctx, env)
    finally:
        IN_ARCHIVES[0] = False


def wrapped_prelink(ctx, adreno_abi=None):
    spec = ctx.board.get("kernel", {}).get("prelink")
    if spec is not None:
        roots = spec.setdefault("roots", [])
        for extra in ("com.apple.driver.IOBluetoothHIDDriver",):
            if extra not in roots:
                roots.append(extra)
                print(f"[tail-build] added prelink root {extra}", flush=True)
    return orig_prelink(ctx, adreno_abi)


kernel.run = filtered_run
kernel.build_archives = filtered_build_archives
kernel.prelink = wrapped_prelink

cli.main(["build", "kernel", "-D", str(DEVICE)])


import hashlib
from pathlib import Path
km = Path.home() / "nt01-ref-work/src/unixnu/out/nt01/macos-27.3-26C5035r/nt01_macos/kernel/kernel.macho"
d = km.read_bytes()
print("KERNEL_SIZE", len(d), "SHA256", hashlib.sha256(d).hexdigest())
for tok in (b"nt01_dp_diag", b"nt01_dpu_diag", b"cu.BLTH", b"W25 RT=", b"pad-dp: ready", b"NT01 bluetooth"):
    print("STR", tok.decode(), d.find(tok))
