#!/usr/bin/env python3
"""Cross-compile and sign QVANISE CoreAudio HAL plug-in (QvaniseAudio.driver) for iPadOS 27 (arm64e-apple-ios27.0)."""
import hashlib
import json
import os
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

IPADOS_ROOT = Path(__file__).resolve().parents[1]
PAD_ROOT = IPADOS_ROOT.parent
QVANISE = PAD_ROOT / ".cache/upstream-qvanise"
SRC = PAD_ROOT / "drivers/PadAudioHal/PadAudioPlugIn.c"
OUT = IPADOS_ROOT / "out/audio-hal"
BUNDLE_REL = "QvaniseAudio.driver"
BUNDLE_ID = "org.unixnu.qvanise.audio"

sys.path.insert(0, str(IPADOS_ROOT / "scripts"))
sys.path.insert(0, str(PAD_ROOT / "scripts"))
from build_ipados27_native_metal import ensure_ios27_sdk, SDK_MAC, WORK
from build_pad_audio_hal import verify_and_cdhash


def main() -> None:
    sdk_ios = ensure_ios27_sdk()
    OUT.mkdir(parents=True, exist_ok=True)
    bundle = OUT / BUNDLE_REL
    if bundle.exists():
        shutil.rmtree(bundle)
    bundle.mkdir(parents=True)
    binary = bundle / "QvaniseAudio"

    llvm = WORK / "llvm-apt/sysroot/usr"
    bindir = WORK / "bin"
    env = dict(
        os.environ,
        PATH=f"{bindir}:{os.environ['PATH']}",
        PAD_METAL_SDK=str(sdk_ios),
        PAD_METAL_BIN=str(bindir),
        PAD_METAL_LLVM=str(llvm / "lib/llvm-24/bin"),
        LD_LIBRARY_PATH=f"{llvm}/lib/x86_64-linux-gnu:{llvm}/lib/llvm-24/lib",
    )

    with tempfile.TemporaryDirectory() as tmp:
        ca_hdr = Path(tmp) / "CoreAudio"
        ca_hdr.mkdir()
        for name in ("AudioServerPlugIn.h", "AudioHardwareBase.h", "AudioHardware.h"):
            (ca_hdr / name).symlink_to(
                SDK_MAC / "System/Library/Frameworks/CoreAudio.framework/Headers" / name
            )
        subprocess.run(
            [
                str(bindir / "clang"),
                "-target", "arm64e-apple-ios27.0",
                "-isysroot", str(sdk_ios),
                "-I", tmp,
                "-I", str(PAD_ROOT / "package"),
                "-I", str(QVANISE / "package"),
                "-O2", "-g0",
                "-Wall", "-Wextra", "-Werror",
                "-bundle",
                "-fvisibility=hidden",
                "-framework", "CoreFoundation",
                "-framework", "IOKit",
                "-o", str(binary),
                str(SRC),
            ],
            env=env,
            check=True,
        )

    subprocess.run([str(llvm / "lib/llvm-24/bin/llvm-strip"), "-x", str(binary)], env=env, check=True)
    subprocess.run(
        [str(PAD_ROOT / ".cache/runtime-tools/ldid16k"), "-S", "-Hsha256", f"-I{BUNDLE_ID}", str(binary)],
        env=env,
        check=True,
    )

    # Verify iOS install names (no /Versions/C/ or macOS framework paths)
    otool_out = subprocess.check_output(
        [str(llvm / "lib/llvm-24/bin/llvm-otool"), "-L", str(binary)],
        env=env,
        text=True,
    )
    for line in otool_out.splitlines()[1:]:
        dep = line.strip().split(" ", 1)[0]
        if "/Versions/" in dep and "IOKit" not in dep:
            raise SystemExit(f"Non-iOS framework install name in QvaniseAudio: {dep}")

    info = plistlib.loads((QVANISE / "hal/Info.plist").read_bytes())
    info["CFBundleExecutable"] = "QvaniseAudio"
    info["CFBundleIdentifier"] = BUNDLE_ID
    info["CFBundleName"] = "QvaniseAudio"
    plist_path = bundle / "Info.plist"
    plist_path.write_bytes(plistlib.dumps(info))

    meta = verify_and_cdhash(binary, BUNDLE_ID)
    plist_sha = hashlib.sha256(plist_path.read_bytes()).hexdigest()
    report = {
        "built": True,
        "target": "ios27",
        "source": str(SRC.relative_to(PAD_ROOT)),
        "bundle": f"audio/{BUNDLE_REL}",
        "cdhash": meta["cdhash"],
        "sha256": meta["sha256"],
        "bytes": meta["bytes"],
        "cpu_subtype": meta["cpu_subtype"],
        "code_directory_page_bytes": meta["code_directory_page_bytes"],
        "files": {
            f"audio/{BUNDLE_REL}/QvaniseAudio": meta["sha256"],
            f"audio/{BUNDLE_REL}/Info.plist": plist_sha,
        },
    }
    (OUT / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"SUCCESS: iOS 27 {BUNDLE_REL} cdhash={meta['cdhash']} bytes={meta['bytes']} page={meta['code_directory_page_bytes']}", flush=True)


if __name__ == "__main__":
    main()
