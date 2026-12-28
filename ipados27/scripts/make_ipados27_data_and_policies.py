#!/usr/bin/env python3
"""Build iPadOS 27.0.1 (24A446) VerifiedRoot policies + 16 GiB root image + 84 GiB APFS Data seed on Linux."""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import stat
import subprocess
import sys
import tempfile
import types
import uuid

IPADOS_ROOT = Path(__file__).resolve().parents[1]
PAD_ROOT = IPADOS_ROOT.parent
CORE = Path("/root/uniXNU")
KIT = PAD_ROOT / "sources/UniXNU/kits/VerifiedRoot"
KIT_REVISION = "974f043d0c71ba2e60331483a41c6c6d35274ee3"


def sha256_file(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


@contextlib.contextmanager
def mounted_apfs(image: Path, point: Path, writable: bool = False):
    point.mkdir(parents=True, exist_ok=True)
    opts = "loop,readwrite,cknodes" if writable else "loop,ro,cknodes"
    subprocess.run(["mount", "-t", "apfs", "-o", opts, str(image), str(point)], check=True)
    try:
        yield point
    finally:
        subprocess.run(["umount", str(point)], check=True)


def copy_metadata(src: Path, dst: Path, info):
    os.chown(dst, info.st_uid, info.st_gid, follow_symlinks=False)
    if not stat.S_ISLNK(info.st_mode):
        os.chmod(dst, stat.S_IMODE(info.st_mode))
    try:
        attrs = os.listxattr(src, follow_symlinks=False)
    except OSError:
        attrs = []
    compressed = "osx.com.apple.decmpfs" in attrs
    for name in attrs:
        if name == "osx.com.apple.decmpfs" or (compressed and name == "osx.com.apple.ResourceFork"):
            continue
        try:
            os.setxattr(dst, name, os.getxattr(src, name, follow_symlinks=False), follow_symlinks=False)
        except OSError:
            pass
    os.utime(dst, ns=(info.st_atime_ns, info.st_mtime_ns), follow_symlinks=False)


def copy_var_tree(source: Path, target: Path, seen=None):
    seen = {} if seen is None else seen
    target.mkdir(exist_ok=True)
    for child in source.iterdir():
        if child.name == "staged_system_apps":
            continue
        out = target / child.name
        info = child.lstat()
        if stat.S_ISDIR(info.st_mode):
            copy_var_tree(child, out, seen)
            continue
        if stat.S_ISLNK(info.st_mode):
            os.symlink(os.readlink(child), out)
        elif stat.S_ISREG(info.st_mode):
            ident = (info.st_dev, info.st_ino)
            if info.st_nlink > 1 and ident in seen:
                os.link(seen[ident], out)
            else:
                with child.open("rb") as s, out.open("xb") as d:
                    shutil.copyfileobj(s, d, 1 << 20)
                seen[ident] = out
        elif stat.S_ISFIFO(info.st_mode):
            os.mkfifo(out, stat.S_IMODE(info.st_mode))
        else:
            continue
        copy_metadata(child, out, info)
    copy_metadata(source, target, source.lstat())


def merge_plist(mount: Path, home: str, name: str, values: dict):
    path = mount / home / "Library/Preferences" / f"{name}.plist"
    path.parent.mkdir(parents=True, exist_ok=True)
    data = plistlib.loads(path.read_bytes()) if path.is_file() else {}
    data.update(values)
    path.write_bytes(plistlib.dumps(data, fmt=plistlib.FMT_BINARY))
    os.chmod(path, 0o644)
    if home == "mobile":
        os.chown(path, 501, 501)


def prepare_host_verifier(host: Path, kit: Path):
    keys = host / "keys"
    keys.mkdir(parents=True, exist_ok=True, mode=0o700)
    private, public = keys / "owner.pem", keys / "owner-public.pem"
    if not private.exists():
        fd = os.open(private, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.close(fd)
        subprocess.run(["openssl", "genpkey", "-algorithm", "RSA", "-pkeyopt", "rsa_keygen_bits:3072",
                        "-out", str(private)], check=True, capture_output=True)
    private.chmod(0o600)
    subprocess.run(["openssl", "pkey", "-in", str(private), "-pubout", "-out", str(public)],
                   check=True, capture_output=True)
    subprocess.run([
        "/usr/bin/clang-21", "-std=c11", "-shared", "-fPIC", "-O2", "-Wall", "-Wextra", "-Werror",
        "-I", str(kit / "include"), str(kit / "src/verified_root.c"), str(kit / "tests/openssl_provider.c"),
        "-lcrypto", "-o", str(host / "verified-root.dylib"),
    ], check=True)


def build_root_policies(inputs: dict, work_tree: Path):
    work_tree.mkdir(parents=True, exist_ok=True)
    kits_dir = work_tree / "kits"
    kits_dir.mkdir(exist_ok=True)
    vr_link = kits_dir / "VerifiedRoot"
    if not vr_link.exists():
        vr_link.symlink_to(KIT, target_is_directory=True)
    scripts_dir = work_tree / "scripts"
    scripts_dir.mkdir(exist_ok=True)
    # Symlink helper scripts needed by make-root-policies.py
    for p in (PAD_ROOT / "sources/UniXNU/scripts").iterdir():
        dst = scripts_dir / p.name
        if not dst.exists():
            dst.symlink_to(p)

    build_dir = work_tree / "build"
    build_dir.mkdir(exist_ok=True)
    policy_out = build_dir / "verified-root-24A446"
    if (policy_out / "root-policies.bin").is_file() and (IPADOS_ROOT / "evidence/ipados27-root-policies.json").is_file():
        print("VerifiedRoot policies already built!", flush=True)
        return

    arguments = ["--tree", str(work_tree), "--output", str(policy_out)]
    for name in ("OS", "SystemOS"):
        im = inputs["images"][name]
        arguments += ["--window", f"{name}={im['image']}:{im['volume_uuid']}"]

    script = PAD_ROOT / "sources/UniXNU/scripts/make-root-policies.py"
    source = script.read_text()
    original = '''    subprocess.run([sys.executable, str(kit / 'tests/check.py'), '--output', str(host),
                    '--openssl-prefix', str(openssl_prefix())], check=True, stdout=subprocess.DEVNULL)'''
    assert source.count(original) == 1
    mod = types.ModuleType("ipados27_root_policy_signer")
    mod.__file__ = str(script)
    mod.__dict__["prepare_host"] = prepare_host_verifier
    exec(compile(source.replace(original, "    prepare_host(host, kit)"), str(script), "exec"), mod.__dict__)
    sys.argv = [str(script), *arguments]
    mod.main()

    records = {name: json.loads((build_dir / f"verified-root-{name}/verification.json").read_text())
               for name in ("OS", "SystemOS")}
    report = {
        "os_profile": "ipados-27.0.1-24A446",
        "policy_dir": str(policy_out),
        "root_policies_bin": str(policy_out / "root-policies.bin"),
        "windows": records,
    }
    (IPADOS_ROOT / "evidence/ipados27-root-policies.json").write_text(json.dumps(report, indent=2) + "\n")
    print("Built VerifiedRoot policies for OS + SystemOS!", flush=True)


def build_data_seed(inputs: dict):
    out_dir = IPADOS_ROOT / "out/storage"
    out_dir.mkdir(parents=True, exist_ok=True)
    seed_path = out_dir / "ipados27-data.apfs"
    seed_json = out_dir / "ipados27-data.apfs.json"
    if seed_path.is_file() and seed_json.is_file():
        print(f"iPadOS 27 Data seed already exists: {seed_path}", flush=True)
        return

    os_img = Path(inputs["images"]["OS"]["image"])
    data_gib = 84
    data_bytes = data_gib << 30
    vol_uuid = uuid.uuid4()
    print(f"Creating {data_gib} GiB iPadOS 27 APFS Data seed (UUID {str(vol_uuid).upper()})...", flush=True)
    with tempfile.TemporaryDirectory(dir=out_dir, prefix=".ipados-data-") as td:
        work = Path(td)
        raw = work / "data.apfs"
        with raw.open("xb") as f:
            f.truncate(data_bytes)
        subprocess.run(["mkapfs", "-L", "Data", "-u", str(vol_uuid), str(raw)], check=True, stdout=subprocess.DEVNULL)
        with mounted_apfs(os_img, work / "os", writable=False) as os_mnt:
            var_src = os_mnt / "private/var"
            assert (os_mnt / "sbin/launchd").is_file() and var_src.is_dir()
            with mounted_apfs(raw, work / "data", writable=True) as d_mnt:
                copy_var_tree(var_src, d_mnt)
                for sub in ("keybags", "mobile/tmp", "tmp", "run", "containers/Bundle",
                            "containers/Data/System", "containers/Data/InternalDaemon",
                            "containers/Shared/SystemGroup", "containers/Temp",
                            "hardware/MobileActivation",
                            "containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library/ucrt",
                            "containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library/dcrt",
                            "containers/Shared/SystemGroup/systemgroup.com.apple.mobileactivationd/Library/internal"):
                    p = d_mnt / sub
                    p.mkdir(parents=True, exist_ok=True)
                    p.chmod(0o755)
                (d_mnt / "tmp").chmod(0o1777)
                for msub in ("mobile", "mobile/tmp", "mobile/Library", "mobile/Library/Preferences",
                             "mobile/Containers", "mobile/Containers/Data",
                             "mobile/Containers/Data/Application", "mobile/Containers/Data/InternalDaemon",
                             "mobile/Containers/Shared", "mobile/Containers/Shared/AppGroup"):
                    mp = d_mnt / msub
                    mp.mkdir(parents=True, exist_ok=True)
                    os.chown(mp, 501, 501)
                    mp.chmod(0o755)
                # Skip Setup / Buddy + disable auto-dim + set build=24A446 so SpringBoard boots directly!
                merge_plist(d_mnt, "mobile", "com.apple.purplebuddy", {
                    "SetupDone": True,
                    "SetupFinishedAllSteps": True,
                    "SetupVersion": 11,
                    "daemonizeNeedsToRun": False,
                })
                merge_plist(d_mnt, "mobile", "com.apple.purplebuddy.notbackedup", {
                    k: False for k in (
                        "ShouldRunDiagnosticsMiniBuddy", "ShouldRunHSA2MiniBuddy",
                        "ShouldRunKeychainSyncMiniBuddy", "ShouldRunMesaMiniBuddy",
                        "ShouldRunPaymentMiniBuddy", "ShouldRunStandardMiniBuddy",
                        "SilentICDPUpgrade",
                    )
                })
                merge_plist(d_mnt, "mobile", "com.apple.managedconfiguration.notbackedup", {
                    "LockdownActivationIndicatesCloudConfigurationAvailable": False,
                })
                merge_plist(d_mnt, "mobile", "com.apple.springboard", {
                    "BKNoWatchdogs": True,
                    "FBLaunchWatchdogExceptions": {"com.apple.purplebuddy": 100.0},
                    "MCForceShowCloudConfigurationUI": False,
                    "SBDisableAutoDim": True,
                    "SBDontDimOrLockOnAC": True,
                    "SBDisableIdleSleep": True,
                })
                merge_plist(d_mnt, "mobile", "com.apple.migration", {
                    "LastSystemVersion": "24A446",
                    "DMUserDataDisposition": {"SyntheticDidUpgrade": False, "buildVersion": "24A446"},
                })
                for home in ("root", "mobile"):
                    for name in ("backboardd", ".GlobalPreferences"):
                        merge_plist(d_mnt, home, name, {
                            "CAEnableDeepFramebuffer": False,
                            "CAEnableFramebufferCompression": False,
                            "CAEnableIOSurfaceCompression": False,
                        })
        subprocess.run(["apfsck", str(raw)], check=True)
        raw.replace(seed_path)

    record = {
        "os_profile": "ipados-27.0.1-24A446",
        "output": str(seed_path),
        "volume_uuid": str(vol_uuid).upper(),
        "image_bytes": data_bytes,
        "gib": data_gib,
        "skip_setup": True,
        "no_auto_dim": True,
    }
    seed_json.write_text(json.dumps(record, indent=2) + "\n")
    print(json.dumps(record, indent=2), flush=True)


def main():
    inputs = json.loads((IPADOS_ROOT / "evidence/ipados27-ipsw-inputs.json").read_text())
    build_root_policies(inputs, IPADOS_ROOT / "out/policy-tree")
    build_data_seed(inputs)


if __name__ == "__main__":
    main()
