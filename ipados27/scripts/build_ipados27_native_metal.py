#!/usr/bin/env python3
"""Build Route 3 native Metal -> Adreno 750 (0x43051401) driver for QVANISE iPadOS 27 (arm64e-apple-ios27.0)."""
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys

IPADOS_ROOT = Path(__file__).resolve().parents[1]
PAD_ROOT = IPADOS_ROOT.parent
sys.path.insert(0, str(PAD_ROOT / "scripts"))
from build_pad_guarded_metal import sha, signed_plugin, write_json
from build_pad_turnip_tiles import WORK, tool_environment
from pad_recorded_bridge import machine_authentication

DRV = Path(os.environ.get("UNIXNU_NATIVE_METAL", str(PAD_ROOT.parent / "NativeMetal"))).resolve()
MESA_SRC = WORK / "upstream-20261126-stage/.cache/mesa-work"
MESA_VENV = WORK / "tree/.cache/mesa-venv"
SDK_MAC = WORK / "sdk-extract/Library/Developer/CommandLineTools/SDKs/MacOSX27.2.sdk"
SDK_IOS = IPADOS_ROOT / ".cache/ios27-sdk"
MESA_IOS = IPADOS_ROOT / ".cache/r3-mesa-ios27"
STAGE = IPADOS_ROOT / ".cache/native-metal-ios27-build"
OUT = IPADOS_ROOT / "out/gpu/linux-native-metal-ios27"

MESA_COMPILER_LIBS = [
    "src/freedreno/ir3/libfreedreno_ir3.a",
    "src/freedreno/isa/libir3encode.a",
    "src/freedreno/isa/libir3decode.a",
    "src/freedreno/common/libfreedreno_common.a",
    "src/freedreno/fdl/libfreedreno_layout.a",
    "src/compiler/nir/libnir.a",
    "src/compiler/isaspec/libisaspec.a",
    "src/compiler/libcompiler.a",
    "src/util/libmesa_util.a",
    "src/c11/impl/libmesa_util_c11.a",
    "src/util/libmesa_util_simd.a",
    "src/util/blake3/libblake3.a",
]


def convert_tbd_to_ios(src_tbd: Path, dst_tbd: Path, strip_versions_a: bool) -> None:
    text = src_tbd.read_text()
    # Add arm64e-ios alongside arm64e-macos in every targets list
    text = re.sub(r"\barm64e-macos\b", "arm64e-ios, arm64e-macos", text)
    if strip_versions_a:
        text = re.sub(r"/Versions/[A-Z]/", "/", text)
    dst_tbd.parent.mkdir(parents=True, exist_ok=True)
    dst_tbd.write_text(text)


def ensure_ios27_sdk() -> Path:
    marker = SDK_IOS / ".ready-v4"
    if marker.is_file():
        return SDK_IOS
    print("[0/6] Preparing self-contained arm64e-ios27 SDK...", flush=True)
    if SDK_IOS.exists():
        shutil.rmtree(SDK_IOS)
    SDK_IOS.mkdir(parents=True, exist_ok=True)

    # 1. usr/include -> symlink to MacOSX27.2.sdk/usr/include
    (SDK_IOS / "usr").mkdir(parents=True, exist_ok=True)
    (SDK_IOS / "usr/include").symlink_to(SDK_MAC / "usr/include", target_is_directory=True)

    # 2. usr/lib: convert all top-level .tbd files + symlinks to arm64e-ios
    lib_dst = SDK_IOS / "usr/lib"
    lib_dst.mkdir(parents=True, exist_ok=True)
    lib_src = SDK_MAC / "usr/lib"
    for item in lib_src.iterdir():
        if item.name == "system" and item.is_dir():
            sys_dst = lib_dst / "system"
            sys_dst.mkdir(exist_ok=True)
            for s in item.iterdir():
                if s.is_symlink():
                    (sys_dst / s.name).symlink_to(os.readlink(s))
                elif s.suffix == ".tbd":
                    convert_tbd_to_ios(s, sys_dst / s.name, strip_versions_a=False)
        elif item.is_symlink():
            (lib_dst / item.name).symlink_to(os.readlink(item))
        elif item.suffix == ".tbd":
            convert_tbd_to_ios(item, lib_dst / item.name, strip_versions_a=False)

    # 3. Convert ALL System/Library/Frameworks + IOGPU PrivateFramework so re-exports resolve cleanly
    fw_src_root = SDK_MAC / "System/Library/Frameworks"
    fw_dst_root = SDK_IOS / "System/Library/Frameworks"
    fw_dst_root.mkdir(parents=True, exist_ok=True)
    for src_fw in fw_src_root.iterdir():
        if not src_fw.name.endswith(".framework") or not src_fw.is_dir():
            continue
        name = src_fw.name[:-len(".framework")]
        strip_va = (name != "IOKit")  # IOKit keeps /Versions/A/IOKit on iOS
        dst_fw = fw_dst_root / src_fw.name
        dst_fw.mkdir(parents=True, exist_ok=True)
        for sub in ("Headers", "Modules", "PrivateHeaders"):
            sp = src_fw / sub
            if sp.exists():
                (dst_fw / sub).symlink_to(sp.resolve(), target_is_directory=True)
        tbd_cand = src_fw / f"{name}.tbd"
        if tbd_cand.exists():
            convert_tbd_to_ios(tbd_cand.resolve(), dst_fw / f"{name}.tbd", strip_versions_a=strip_va)
    # Also IOGPU PrivateFramework
    src_iogpu = SDK_MAC / "System/Library/PrivateFrameworks/IOGPU.framework"
    dst_iogpu = SDK_IOS / "System/Library/PrivateFrameworks/IOGPU.framework"
    dst_iogpu.mkdir(parents=True, exist_ok=True)
    for sub in ("Headers", "Modules", "PrivateHeaders"):
        sp = src_iogpu / sub
        if sp.exists():
            (dst_iogpu / sub).symlink_to(sp.resolve(), target_is_directory=True)
    convert_tbd_to_ios((src_iogpu / "IOGPU.tbd").resolve(), dst_iogpu / "IOGPU.tbd", strip_versions_a=True)

    marker.write_text("ok\n")
    return SDK_IOS


def ensure_mesa_ios27(env: dict, sdk: Path) -> None:
    if all((MESA_IOS / rel).is_file() for rel in MESA_COMPILER_LIBS):
        print("[1/6] Mesa ios27 compiler archives already built.", flush=True)
        return
    print("[1/6] Building Mesa 85fda3b36405 compiler static archives for arm64e-apple-ios27.0...", flush=True)
    STAGE.mkdir(parents=True, exist_ok=True)
    cross = STAGE / "mesa-ios27.cross"
    clang = str(WORK / "bin/clang")
    clangxx = str(WORK / "bin/clang++")
    ar = str(WORK / "bin/llvm-ar")
    strip = str(WORK / "bin/llvm-strip")
    cross.write_text(f"""[binaries]
c = '{clang}'
cpp = '{clangxx}'
objc = '{clang}'
ar = '{ar}'
strip = '{strip}'
pkg-config = '/usr/bin/false'

[host_machine]
system = 'darwin'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'

[properties]
needs_exe_wrapper = true

[built-in options]
c_args = ['-target', 'arm64e-apple-ios27.0', '-isysroot', '{sdk}', '-fstack-protector-strong']
cpp_args = ['-target', 'arm64e-apple-ios27.0', '-isysroot', '{sdk}', '-fstack-protector-strong']
objc_args = ['-target', 'arm64e-apple-ios27.0', '-isysroot', '{sdk}', '-fstack-protector-strong']
c_link_args = ['-target', 'arm64e-apple-ios27.0', '-isysroot', '{sdk}', '-fstack-protector-strong']
cpp_link_args = ['-target', 'arm64e-apple-ios27.0', '-isysroot', '{sdk}', '-fstack-protector-strong']
objc_link_args = ['-target', 'arm64e-apple-ios27.0', '-isysroot', '{sdk}', '-fstack-protector-strong']
""")
    meson = str(MESA_VENV / "bin/meson")
    ninja = shutil.which("ninja") or str(MESA_VENV / "bin/ninja")
    if not (MESA_IOS / "build.ninja").is_file():
        if MESA_IOS.exists():
            shutil.rmtree(MESA_IOS)
        subprocess.run([
            meson, "setup", str(MESA_IOS), str(MESA_SRC),
            "-Dbuildtype=release", "-Db_ndebug=true",
            "-Dgallium-drivers=", "-Dvulkan-drivers=freedreno", "-Dfreedreno-kmds=darwin",
            f"-Dtu-darwin-abi-dir={WORK / 'upstream-20261126-stage/drivers/Adreno740'}",
            "-Dplatforms=macos", "-Dglx=disabled", "-Degl=disabled", "-Dgbm=disabled",
            "-Dopengl=false", "-Dgles1=disabled", "-Dgles2=disabled",
            "-Dllvm=disabled", "-Dxmlconfig=disabled", "-Dshader-cache=disabled",
            "-Dtools=", "-Dbuild-tests=false", "-Dvideo-codecs=", "-Dvulkan-layers=",
            "-Dlibunwind=disabled", "-Dlmsensors=disabled", "-Dvalgrind=disabled",
            "-Dzstd=disabled", "-Dwrap_mode=nofallback",
            f"--cross-file={cross}",
        ], check=True, env=env)
    subprocess.run([ninja, "-C", str(MESA_IOS), "-j", str(os.cpu_count() or 8), *MESA_COMPILER_LIBS],
                   check=True, env=env)


def ensure_pac_tool(env: dict) -> Path:
    llvm = Path(env["PAD_METAL_LLVM"])
    headers = llvm.parent / "include"
    libs = llvm.parents[2] / "lib/x86_64-linux-gnu"
    work = STAGE / "arm64e-ir"
    work.mkdir(parents=True, exist_ok=True)
    orig = PAD_ROOT / "toolchain/pad_rust_arm64e.cpp"
    source = work / "pad_rust_arm64e_ios.cpp"
    text = orig.read_text().replace('starts_with("arm64e-apple-macos")', 'starts_with("arm64e-apple-ios")')
    if not source.exists() or source.read_text() != text:
        source.write_text(text)
    compiler = work / "pad-rust-arm64e-ios"
    if not compiler.exists() or compiler.stat().st_mtime < source.stat().st_mtime:
        subprocess.run([
            "g++", "-std=c++17", "-O2", "-I", str(headers), str(source),
            "-L", str(libs), f"-Wl,-rpath-link,{libs}", "-l:libLLVM-24.so", "-o", str(compiler),
        ], env=env, check=True)
    return compiler


def build_rust_authenticated(env: dict, sdk: Path) -> tuple[Path, dict]:
    llvm = Path(env["PAD_METAL_LLVM"])
    rust_env = dict(
        env,
        PATH=f"{WORK}/bin:/root/.cargo/bin:{env['PATH']}",
        RUSTUP_HOME=str(WORK / "rustup"),
        CARGO_HOME=str(WORK / "cargo"),
        CARGO_NET_OFFLINE="true",
        SDKROOT=str(sdk),
        CC_arm64e_apple_ios=str(WORK / "bin/clang"),
        CXX_arm64e_apple_ios=str(WORK / "bin/clang++"),
        AR_arm64e_apple_ios=str(WORK / "bin/llvm-ar"),
        IPHONEOS_DEPLOYMENT_TARGET="27.0",
        RUSTC_BOOTSTRAP="1",
    )
    cargo = shutil.which("cargo", path=rust_env["PATH"]) or "/root/.cargo/bin/cargo"
    target_dir = STAGE / "rust-target"
    manifest = DRV / "rust/native-metal-v2-ffi/Cargo.toml"

    print("[2/6] Building Rust native-metal-v2-ffi (arm64e-apple-ios, llvm-bc)...", flush=True)
    subprocess.run([
        cargo, "+1.98.0", "-Z", "build-std=std,panic_unwind", "rustc", "--release",
        "--manifest-path", str(manifest),
        "--target", "arm64e-apple-ios",
        "--target-dir", str(target_dir),
        "--lib", "--", "--emit=llvm-bc", "-Csave-temps",
    ], check=True, env=rust_env)

    raw_archive = target_dir / "arm64e-apple-ios/release/libnative_metal_v2_ffi.a"
    assert raw_archive.is_file(), f"Missing {raw_archive}"

    print("[3/6] Running pad-rust-arm64e PAC authentication on Rust IR...", flush=True)
    pac_tool = ensure_pac_tool(env)
    work = STAGE / "arm64e-ir"
    deps_dir = target_dir / "arm64e-apple-ios/release/deps"
    members = subprocess.check_output([llvm / "llvm-ar", "t", str(raw_archive)], env=env, text=True).splitlines()
    compiled, rows = [], []
    for idx, member in enumerate(members):
        stem = Path(member).stem
        bc_path = deps_dir / f"{stem}.bc"
        if bc_path.is_file():
            input_ir = bc_path
        else:
            raw_obj = work / f"member-{idx}.raw.o"
            with raw_obj.open("wb") as f:
                subprocess.run([llvm / "llvm-ar", "p", str(raw_archive), member], env=env, check=True, stdout=f)
            input_ir = work / f"member-{idx}.input.bc"
            subprocess.run([llvm / "llvm-objcopy", "--dump-section", f"__LLVM,__bitcode={input_ir}",
                            str(raw_obj), str(work / f"member-{idx}.stripped.o")], check=True, env=env)
        signed_bc = work / f"member-{idx}.auth.bc"
        out_obj = work / f"member-{idx}.o"
        counts = subprocess.check_output([str(pac_tool), str(input_ir), str(signed_bc)], env=env, text=True)
        m = re.fullmatch(r"Signed function addresses (\d+), authenticated indirect calls (\d+)\n", counts)
        assert m, f"Unexpected pac output: {counts!r}"
        subprocess.run([llvm / "llc", "-O=3", "-filetype=obj", "-relocation-model=pic",
                        str(signed_bc), "-o", str(out_obj)], env=env, check=True)
        rows.append(dict(member=member, signed_addresses=int(m[1]), authenticated_calls=int(m[2])))
        compiled.append(out_obj)

    final_archive = work / "libnative_metal_v2_ffi_authenticated.a"
    final_archive.unlink(missing_ok=True)
    subprocess.run([llvm / "llvm-ar", "rcsD", str(final_archive), *[str(c) for c in compiled]], check=True, env=env)
    return final_archive, dict(mode="native-obj", modules=len(rows))


def compile_parallel(jobs, env):
    def _run(job):
        cmd, out_obj = job
        out_obj.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(cmd, env=env, check=True)
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 4)) as pool:
        for f in [pool.submit(_run, j) for j in jobs]:
            f.result()


def build_cpp_libs(env: dict, sdk: Path) -> tuple[Path, Path]:
    cxx = str(WORK / "bin/clang++")
    ar = str(Path(env["PAD_METAL_LLVM"]) / "llvm-ar")
    base_flags = [
        cxx, "-target", "arm64e-apple-ios27.0", "-mtune=cortex-x4",
        "-isysroot", str(sdk), "-std=c++20", "-O3", "-g", "-DNDEBUG=1",
        "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra",
        "-Wno-unused-parameter", "-Wno-missing-field-initializers",
    ]
    print("[4/6] Compiling pm4-a740 and air-to-nir (arm64e-apple-ios27.0)...", flush=True)
    pm4_dir = DRV / "cpp/pm4-a740"
    pm4_objs, jobs = [], []
    for name in ("descriptors_a740.cpp", "emitter.cpp", "gmem_a740.cpp", "ib_writer.cpp", "sysmem_3d.cpp", "ubwc_a740.cpp"):
        obj = STAGE / "obj/pm4" / f"{Path(name).stem}.o"
        pm4_objs.append(obj)
        jobs.append((base_flags + [
            "-I", str(DRV / "schema/include"), "-I", str(pm4_dir / "include"),
            "-isystem", str(pm4_dir / "third_party/mesa-registers/generated"),
            "-c", str(pm4_dir / "src" / name), "-o", str(obj),
        ], obj))

    air_dir = DRV / "cpp/air-to-nir"
    air_objs = []
    air_flags = [
        "-DNM_AIR_HAS_MESA=1", "-DHAVE_FUNC_ATTRIBUTE_PACKED=1",
        "-DUTIL_ARCH_LITTLE_ENDIAN=1", "-DUTIL_ARCH_BIG_ENDIAN=0",
        "-DHAVE_PTHREAD=1", "-DHAVE_TIMESPEC_GET=1", "-DHAVE_STRUCT_TIMESPEC=1",
        "-Wno-deprecated-declarations", "-Wno-c99-designator",
        "-Wno-nested-anon-types", "-Wno-gnu-anonymous-struct",
        "-I", str(air_dir / "include"), "-I", str(air_dir / "src"),
        "-isystem", str(MESA_SRC / "include"), "-isystem", str(MESA_SRC / "src"),
        "-isystem", str(MESA_SRC / "src/compiler"), "-isystem", str(MESA_SRC / "src/compiler/nir"),
        "-isystem", str(MESA_SRC / "src/freedreno"), "-isystem", str(MESA_SRC / "src/freedreno/common"),
        "-isystem", str(MESA_SRC / "src/freedreno/ir3"),
        "-isystem", str(MESA_IOS / "src"), "-isystem", str(MESA_IOS / "src/compiler"),
        "-isystem", str(MESA_IOS / "src/compiler/nir"), "-isystem", str(MESA_IOS / "src/freedreno/ir3"),
        "-isystem", str(MESA_IOS / "src/freedreno/isa"),
    ]
    for name in ("mtlb_parser.cpp", "bitcode_reader.cpp", "air_metadata.cpp", "air_to_nir.cpp",
                 "ir3_pipeline.cpp", "air_to_nir_cabi.cpp", "air_cache.cpp"):
        obj = STAGE / "obj/air" / f"{Path(name).stem}.o"
        air_objs.append(obj)
        jobs.append((base_flags + air_flags + ["-c", str(air_dir / "src" / name), "-o", str(obj)], obj))

    compile_parallel(jobs, env)
    pm4_lib, air_lib = STAGE / "libpm4_a740.a", STAGE / "libair_to_nir.a"
    pm4_lib.unlink(missing_ok=True)
    air_lib.unlink(missing_ok=True)
    subprocess.run([ar, "rcsD", str(pm4_lib), *[str(o) for o in pm4_objs]], env=env, check=True)
    subprocess.run([ar, "rcsD", str(air_lib), *[str(o) for o in air_objs]], env=env, check=True)
    return pm4_lib, air_lib


def link_and_sign(env: dict, sdk: Path, rust_lib: Path, pm4_lib: Path, air_lib: Path, rust_rec: dict) -> None:
    cxx = str(WORK / "bin/clang++")
    llvm = Path(env["PAD_METAL_LLVM"])
    signer = str(PAD_ROOT / ".cache/runtime-tools/ldid16k")

    print("[5/6] Compiling NativeAdrenoMetalV2.mm and linking arm64e-apple-ios27.0 bundle...", flush=True)
    objc_obj = STAGE / "obj/NativeAdrenoMetalV2.o"
    objc_obj.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([
        cxx, "-target", "arm64e-apple-ios27.0", "-mtune=cortex-x4",
        "-isysroot", str(sdk), "-std=c++20", "-O3", "-g", "-DNDEBUG=1",
        "-fno-exceptions", "-fno-objc-exceptions", "-fno-rtti", "-fobjc-arc",
        "-DNM_V2_HAS_AIR_COMPILER=1", "-DNM_V2_HAS_AIR_CACHE=1",
        "-Wno-deprecated-declarations", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
        "-I", str(DRV / "schema/include"), "-I", str(DRV / "cpp/pm4-a740/include"),
        "-I", str(DRV / "cpp/air-to-nir/include"), "-I", str(DRV / "objc/NativeAdrenoMetalV2"),
        "-c", str(DRV / "objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm"), "-o", str(objc_obj),
    ], env=env, check=True)

    out_bin_raw = STAGE / "NativeAdrenoMetal.raw"
    subprocess.run([
        cxx, "-target", "arm64e-apple-ios27.0", "-isysroot", str(sdk),
        "-bundle", "-Wl,-dead_strip",
        str(objc_obj), str(rust_lib), str(pm4_lib), str(air_lib),
        *[str(MESA_IOS / rel) for rel in MESA_COMPILER_LIBS],
        "-lobjc", "-lc++", "-lz", "-lm",
        "-framework", "Foundation", "-framework", "CoreFoundation",
        "-framework", "Metal", "-framework", "IOSurface", "-framework", "IOKit",
        "-F", str(sdk / "System/Library/PrivateFrameworks"), "-framework", "IOGPU",
        "-o", str(out_bin_raw),
    ], env=env, check=True)

    print("[6/6] Auditing PAC, zero-Vulkan, and signing flat iPadOS bundle (16 KiB pages)...", flush=True)
    pac_counts = machine_authentication(llvm, out_bin_raw, env)
    assert pac_counts.get("blraaz", 0) > 0 and pac_counts.get("retab", 0) > 0, f"PAC check failed: {pac_counts}"
    print(f"  PAC audit OK: {pac_counts}", flush=True)

    if OUT.exists():
        shutil.rmtree(OUT)
    # iPadOS flat bundle layout: NativeAdrenoMetal.bundle/{NativeAdrenoMetal,Info.plist,_CodeSignature/CodeResources}
    bundle = OUT / "staging/NativeAdrenoMetal.bundle"
    bundle.mkdir(parents=True, exist_ok=True)
    binary = bundle / "NativeAdrenoMetal"
    shutil.copyfile(out_bin_raw, binary)
    subprocess.run([str(llvm / "llvm-strip"), "-x", str(binary)], check=True, env=env)
    binary.chmod(0o755)

    info_plist = {
        "CFBundleExecutable": "NativeAdrenoMetal",
        "CFBundleIdentifier": "org.blu-sharky.NativeAdrenoMetal",
        "CFBundlePackageType": "BNDL",
        "CFBundleShortVersionString": "3",
        "CFBundleVersion": "3",
        "MinimumOSVersion": "27.0",
        "NSPrincipalClass": "NativeAdrenoMetalDevice",
    }
    (bundle / "Info.plist").write_bytes(plistlib.dumps(info_plist, fmt=plistlib.FMT_XML))

    code_sig = bundle / "_CodeSignature"
    code_sig.mkdir(parents=True, exist_ok=True)
    code_resources = {
        "files": {}, "files2": {},
        "rules": {"^.*": True, "^.*\\.lproj/": {"optional": True, "weight": 1000.0}},
        "rules2": {"^.*": True, "^Info\\.plist$": {"omit": True, "weight": 20.0},
                   "^_CodeSignature/": {"omit": True, "weight": 2000.0}},
    }
    seal = code_sig / "CodeResources"
    seal.write_bytes(plistlib.dumps(code_resources))
    subprocess.run([
        signer, "-S", "-Hsha256", "-Iorg.blu-sharky.NativeAdrenoMetal",
        f"-E1:{bundle / 'Info.plist'}", f"-E3:{seal}", str(binary),
    ], check=True, env=env)
    # Extract CDHash via ldid16k -h
    info_out = subprocess.check_output([signer, "-h", str(binary)], text=True, env=env)
    m = re.search(r"CDHash=([0-9a-f]{40})", info_out)
    assert m, f"No CDHash in ldid output: {info_out}"
    cdhash = m.group(1)

    record = {
        "architecture": "route3-native-metal-a750-ios27",
        "target": "ios27",
        "chip_id": "0x43051401",
        "pac_counts": pac_counts,
        "rust_authenticated": rust_rec,
        "plugin": {"path": str(binary), "cdhash": cdhash, "bytes": binary.stat().st_size, "sha256": sha(binary)},
        "bundle": str(bundle),
    }
    write_json(OUT / "plugin-build.json", record)
    print(f"SUCCESS: iPadOS 27 NativeAdrenoMetal.bundle built! CDHash={cdhash} ({binary.stat().st_size} bytes)", flush=True)


def main():
    env = tool_environment()
    sdk = ensure_ios27_sdk()
    ensure_mesa_ios27(env, sdk)
    rust_lib, rust_rec = build_rust_authenticated(env, sdk)
    pm4_lib, air_lib = build_cpp_libs(env, sdk)
    link_and_sign(env, sdk, rust_lib, pm4_lib, air_lib, rust_rec)


if __name__ == "__main__":
    main()
