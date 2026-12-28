#!/usr/bin/env python3
"""Top-level builder for the QVANISE native 16 KiB arm64e iPadOS 27.0.1 (24A446) kernel."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

IPADOS_ROOT = Path(__file__).resolve().parents[1]
PAD_ROOT = IPADOS_ROOT.parent
UNIXNU = PAD_ROOT / "sources/UniXNU"
sys.path.insert(0, str(UNIXNU / "scripts"))
from unixnu import cli
from unixnu.config import Context, parse_config


def main():
    os.environ["UNIXNU_TOOLCHAIN"] = str(PAD_ROOT / ".cache/pad-toolchain")
    os.environ["UNIXNU_PAD_DIRECT_UFS"] = "1"
    os.environ["UNIXNU_PAD_DPU_COMMIT_ACTIVE"] = "1"
    os.environ["UNIXNU_PAD_BACKLIGHT_PM"] = "1"
    os.environ["UNIXNU_PAD_DPU_FENCE_GATE"] = "1"
    os.environ["UNIXNU_PAD_A750_GMU_DMA"] = "1"
    os.environ["UNIXNU_PAD_A750_GMU_FIRMWARE"] = "1"
    os.environ["UNIXNU_PAD_A750_CLIENT_VM"] = "1"
    os.environ["UNIXNU_PAD_A750_GRAPHICS"] = "1"
    os.environ["UNIXNU_PAD_A750_CP_TIMESTAMPS"] = "1"
    os.environ["UNIXNU_PAD_WIFI_STACK"] = "1"
    os.environ["UNIXNU_PAD_BLUETOOTH"] = "1"
    os.environ["UNIXNU_PAD_IRIS33"] = "1"

    seed_rec = json.loads((IPADOS_ROOT / "out/storage/ipados27-data.apfs.json").read_text())
    pol_rec = json.loads((IPADOS_ROOT / "evidence/ipados27-root-policies.json").read_text())

    # Prepare uniXNU context targeting ipados-27.0.1-24A446 inside ipados27/out/build
    args = cli.parser().parse_args(["build", "kernel", "-D", str(IPADOS_ROOT), "--os", "ipados-27"])
    ctx = Context(args)
    # Keep all build outputs strictly inside /root/unixnuPad/ipados27/out/build
    rel_work = ctx.work.relative_to(ctx.out_root)
    ctx.out_root = IPADOS_ROOT / "out/build"
    ctx.work = ctx.out_root / rel_work
    ctx.tree = ctx.work / "tree"
    ctx.logs = ctx.work / "logs"
    ctx.config_path = ctx.work / ".config"

    # Ensure ipsw kernelcache is available where uniXNU expects it
    ipsw_cache = ctx.out_root / "ipsw/24A446"
    ipsw_cache.mkdir(parents=True, exist_ok=True)
    kc_dst = ipsw_cache / "kernelcache.decompressed"
    kc_src = IPADOS_ROOT / ".cache/ipsw/24A446/kernelcache.decompressed"
    if not kc_dst.exists():
        kc_dst.symlink_to(kc_src)

    # Stage upstream Adreno740 PR #39 view
    a750_src = PAD_ROOT / ".cache/pad-metal-linux/qvanise-adreno740-pr39"
    view = ctx.work / "a750-upstream/Adreno740"
    if view.exists():
        shutil.rmtree(view)
    view.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(a750_src, view, ignore=shutil.ignore_patterns(".git", "build", "out", "tests"))
    os.environ["UNIXNU_PAD_ADRENO_SOURCE"] = str(view)
    has_scoped = "qvanise_scoped_maintenance" in (view / "NativeAdrenoVm.cpp").read_text()
    os.environ["UNIXNU_PAD_SCOPED_IMPORTS"] = "1" if has_scoped else "0"
    os.environ["UNIXNU_PAD_A750_BATCH_RETIRE"] = "0"

    # Assemble .config with the actual iPadOS 27 Data APFS volume UUID
    cfg_text = (IPADOS_ROOT / "configs/qvanise_ipados27_defconfig").read_text()
    cfg_text += f'\nCONFIG_XNU_OWNER_DATA_VOLUME_UUID={json.dumps(seed_rec["volume_uuid"])}\n'
    ctx.work.mkdir(parents=True, exist_ok=True)
    ctx.config_path.write_text(cfg_text)
    ctx.config = parse_config(cfg_text)

    # Symlink VerifiedRoot policies & host verifier into tree/build
    pol_tree = Path(pol_rec["policy_dir"]).parent
    build_dir = ctx.tree / "build"
    build_dir.mkdir(parents=True, exist_ok=True)
    for name in ("verified-root-OS", "verified-root-SystemOS", "verified-root-24A446", "verified-root-host"):
        lnk = build_dir / name
        src = pol_tree / name
        if lnk.is_symlink():
            lnk.unlink()
        if src.exists():
            lnk.symlink_to(src, target_is_directory=True)

    # Copy fakeroot cache if needed
    fakeroot_src = PAD_ROOT / "out/build/qvanise/macos-27.3-26C5035r/qvanise_macos/tree/.cache/fakeroot"
    fakeroot_dst = ctx.tree / ".cache/fakeroot"
    if fakeroot_src.is_dir() and not fakeroot_dst.exists():
        fakeroot_dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(fakeroot_src, fakeroot_dst, symlinks=True)

    # Linux iig compatibility wrapper
    toolchain = Path(os.environ["UNIXNU_TOOLCHAIN"]).resolve()
    generator = toolchain / "XcodeDefault.xctoolchain/usr/bin/iig"
    adapter = PAD_ROOT / "scripts/pad_kernel_iig.py"
    os.environ["IIG"] = shlex.join([sys.executable, str(adapter), str(generator)])
    os.environ["UNIXNU_PAD_IIG_COMPAT"] = str(adapter)
    os.environ["IPADOS27_EXTRA_REFERENCE"] = str(
        ctx.tree / "build/xnu/fileset-reference/mach.release.bcm2837.unstripped.noctf"
    )

    cli.cmd_build(ctx)

    linked = json.loads((ctx.work / "kernel/kernel.json").read_text())
    report = {
        "os_profile": "ipados-27.0.1-24A446",
        "selected_page_size": 16384,
        "data_volume_uuid": seed_rec["volume_uuid"],
        "kernel": linked["output"],
        "kernel_sha256": linked["candidate_sha256"],
        "native_sha256": linked["inputs"]["native_sha256"],
        "mapping_complete": linked["mapping_complete"],
        "missing": linked["missing"],
        "stubbed": linked["stubbed"],
        "loadable": linked["loadable"],
    }
    (IPADOS_ROOT / "evidence/ipados27-kernel-build.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2), flush=True)


if __name__ == "__main__":
    main()
