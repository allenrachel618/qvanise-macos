#!/usr/bin/env python3
"""Offline CI preflight: catch version-skew / missing-input failures before dispatch.

Run locally in WSL (or add to the CI 'Offline gates' step) to avoid paying a
macOS runner build for a failure that is detectable offline.
Never prints tokens or private values.
"""
import ast
import os
import re
import sys
import tomllib
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
UNIXNU = Path(os.environ.get("UNIXNU_ROOT", "/home/rog/projects/UniXNU")).resolve()
FEEDS = UNIXNU / "out/feeds"
failures = []
checks = 0


def check(cond, label, detail=""):
    global checks
    checks += 1
    if not cond:
        failures.append(f"{label}: {detail}" if detail else label)


def load_toml(path):
    with path.open("rb") as fh:
        return tomllib.load(fh)


board = load_toml(DEVICE / "board.toml")
components = load_toml(UNIXNU / "components.toml")
comp_entries = components.get("component", [])
ids = {v.get("id") for v in comp_entries if isinstance(v, dict)} if isinstance(comp_entries, list) \
    else {v.get("id") for v in comp_entries.values() if isinstance(v, dict)}
included = board["components"]["include"]
for cid in included:
    check(cid in ids, f"component {cid} in UniXNU/components.toml")
for required in ("RamBlock", "ShengUfs", "QcomGeniSpi"):
    check(required in included, f"required Stage-1 component {required} in board.toml include")

archives = [str(x).split()[0].removeprefix("component:") for x in board["kernel"]["archives"]]
scripts_dir = DEVICE / "scripts"
upstream_scripts = UNIXNU / "scripts"
for entry in archives:
    name = entry.split()[0].lstrip("component:")
    if name.startswith("build-"):
        found = (scripts_dir / name).is_file() or (upstream_scripts / name).is_file()
        check(found, f"archive script {name} present")
for path in sorted(scripts_dir.glob("*.py")):
    try:
        ast.parse(path.read_text())
    except SyntaxError as e:
        check(False, f"syntax {path.name}", str(e))

# Mirror UniXNU/scripts/unixnu/kernel.py:archive_plan() to catch missing
# component: / embedded_components coverage before dispatch.
specs_all = {c["id"]: c for c in comp_entries if isinstance(c, dict) and "id" in c}
selected = set(included)
queue = list(included)
while queue:
    dep_list = specs_all.get(queue.pop(), {}).get("dependencies", [])
    for dep in dep_list:
        if dep not in selected:
            selected.add(dep)
            queue.append(dep)
specs = {cid: specs_all[cid] for cid in selected if cid in specs_all}
required = {name for name, spec in specs.items()
            if spec.get("build") and spec.get("build_stage", "kernel") == "kernel"}
providers = board["kernel"].get("embedded_components", {})
entries = board["kernel"]["archives"]
for identifier, command in providers.items():
    check(identifier in specs, f"embedded_components {identifier} selected")
    check(entries.count(command) == 1, f"embedded_components {identifier} archive command unique")
    check("component:" + identifier not in entries, f"embedded_components {identifier} has no standalone recipe")
visited = set()


def add_component(identifier):
    if identifier in visited:
        return
    spec = specs.get(identifier)
    if spec is None:
        check(False, f"archive_plan component {identifier} selected")
        return
    check(identifier not in providers, f"archive_plan {identifier} embedded order")
    for dep in spec.get("dependencies", []):
        add_component(dep)
    visited.add(identifier)


for entry in entries:
    if entry.startswith("component:"):
        add_component(entry.split(":", 1)[1])
    else:
        for identifier, command in providers.items():
            if command == entry:
                for dep in specs.get(identifier, {}).get("dependencies", []):
                    add_component(dep)
                visited.add(identifier)
check(not (required - visited), "archive_plan covers required components",
      ", ".join(sorted(required - visited)))

# Every force-loaded archive in defconfig must be produced by a board archive script.
defconfig = (DEVICE / "configs/qvanise_macos_defconfig").read_text()
m = re.search(r'CONFIG_XNU_EXTRA_LD_ARCHIVES="([^"]+)"', defconfig)
extra_archives = re.findall(r'/([A-Za-z0-9_.-]+\.a)', m.group(1)) if m else []
archive_sources_text = "\n".join(
    (scripts_dir / entry.split()[0].lstrip("component:")).read_text()
    for entry in archives if entry.startswith("build") and (scripts_dir / entry.split()[0]).is_file())
for archive in extra_archives:
    check(archive in archive_sources_text, f"force-loaded archive {archive} has a producer")

# CI restores these into device/ from the private UniXNU mirror / secret bundle.
CI_RESTORED = {
    "local.toml",
    "private/evidence/manifest.json",
    "sources/UniXNU-qvanise/package/QcomRpmh.c",
    "sources/UniXNU-qvanise/package/QcomRpmh.h",
    "sources/UniXNU-qvanise/package/GpuPowerBoard.h",
    "sources/UniXNU-qvanise/scripts/build-gop-legacy-display-27.py",
    "sources/QvaniseHidInput/NativeHidInput.cpp",
    "sources/UniXNU-qvanise/drivers/QcomDwc3/QcomDwc3.cpp",
    "sources/UniXNU-qvanise/drivers/QcomDwc3/QcomEusb2Phy.h",
    "sources/UniXNU-qvanise/drivers/QcomDwc3/QcomQmpUsb3.h",
    "sources/UniXNU-qvanise/drivers/QcomDwc3/QcomUcsi.h",
    "sources/UniXNU-qvanise/package/QcomSmem.c",
    "sources/UniXNU-qvanise/package/QcomSmem.h",
    "sources/UniXNU-qvanise/package/QcomSmp2p.c",
    "sources/UniXNU-qvanise/package/QcomSmp2p.h",
    "sources/UniXNU-qvanise/package/QcomGlink.c",
    "sources/UniXNU-qvanise/package/QcomGlink.h",
    "sources/UniXNU-qvanise/package/QvaniseGpr.c",
    "sources/UniXNU-qvanise/package/QvaniseGpr.h",
    "sources/UniXNU-qvanise/package/GeniI2c.c",
    "sources/UniXNU-qvanise/package/GeniI2c.h",
    "sources/UniXNU-qvanise/package/QcomScm.h",
}
# Referenced only behind off-by-default Stage-2 env gates (touch / wifi / iris).
STAGE2_OPTIONAL_PREFIXES = (
    "sources/ShengNovatekTouch",
    "package/PadTouchTransport.cpp",
    "package/PadQupSerialVote.cpp",
    "package/PadWifiRuntime.cpp",
    "package/PadIrisFirmware.c",
    "package/iris33",
    "sources/UniXNU-qvanise/drivers/Ath12kWifi",
    "sources/UniXNU-sm8550-common/kits/Sm8550Platform",
    "out/power-caihong/oneplus/vpu33_4v.mbn",
    "sources/UniXNU",
)
storage_script = (scripts_dir / "build_pad_source_storage.py").read_text()
refs = sorted(set(re.findall(r'device / ["\']([^"\']+)["\']', storage_script)))
for ref in refs:
    # package/scripts are the vroot inputs; the legacy UFS path is the upstream anchor
    # that build_pad_source_storage.py rewrites to the QvaniseUfs source view.
    if ref in ("package", "scripts", "drivers/ShengUfs/NativeUfs.cpp"):
        continue
    if (DEVICE / ref).exists() or ref in CI_RESTORED:
        continue
    if ref.startswith(STAGE2_OPTIONAL_PREFIXES) or ref.endswith(
            ("prepare_pad_wifi_inputs.py", "build_pad_ath12k.py")):
        continue
    check(False, f"unresolved device input {ref}")

# Exact-match anchors in the storage builder against the pinned ShengUfs feed.
feed = next((p for p in sorted(FEEDS.glob("ShengUfs-*")) if (p / "RootCommands.h").is_file()), None)
if feed is None:
    print("CI_PREFLIGHT note: pinned ShengUfs feed not fetched yet; skipping exact-match anchor checks")
else:
    tree = ast.parse(storage_script)
    anchors = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) for t in node.targets):
            if node.targets[0].id in ("commands_changes", "changes"):
                anchors[node.targets[0].id] = ast.literal_eval(node.value)
    for key, filename in (("commands_changes", "RootCommands.h"), ("changes", "NativeUfs.cpp")):
        src = (feed / filename).read_text()
        for i, old in enumerate(anchors.get(key, {}), 1):
            check(src.count(old) <= 1, f"{filename} exact-match anchor #{i} ambiguous")
    feed_ufs = (feed / "NativeUfs.cpp").read_text()
    check("native_ufs_dpu_writeback" in feed_ufs and "gPoisonLatched" in feed_ufs,
          "pinned ShengUfs feed carries the DPU writeback and the poison latch")

# Signed root-policy headers shipped in the device repository (copied into
# tree/scripts/policies by unixnu/tree.py) must cover all three 26C62 windows
# and match the [root] pins; archive-09 reads them when no local verified-root exists.
build_id = str(board["ipsw"]["build"])
shipped = sorted((scripts_dir / "policies").glob(f"*{build_id}")) if (scripts_dir / "policies").is_dir() else []
check(len(shipped) == 1, f"exactly one shipped policy dir *{build_id}", str([p.name for p in shipped]))
if len(shipped) == 1:
    root = board["root"]
    anchors = set()
    for window, key in (("OS", "os"), ("SystemOS", "systemos"), ("App", "app")):
        wdir = shipped[0] / window
        pin, uuid = root[key + "_image_sha256"], root[key + "_volume_uuid"]
        header_path, key_path, record_path = (
            wdir / "manifest.header.bin", wdir / "trusted-key.bin", wdir / "verification.json")
        header = header_path.read_bytes() if header_path.is_file() else b""
        anchor = key_path.read_bytes() if key_path.is_file() else b""
        record = {}
        if record_path.is_file():
            try:
                record = __import__("json").loads(record_path.read_text())
            except ValueError:
                record = {}
        check(len(header) == 544 and header[56:88].hex() == pin, f"policy {window} header matches pin")
        check(len(anchor) == 395, f"policy {window} trusted key is 395 bytes")
        check(record.get("real_c_signature_and_block_verification") is True
              and record.get("image_sha256") == pin
              and record.get("volume_uuid") == uuid.upper()
              and record.get("trusted_key_sha256") == __import__("hashlib").sha256(anchor).hexdigest(),
              f"policy {window} verification record matches pin and anchor")
        anchors.add(anchor)
    check(len(anchors) == 1 and len(next(iter(anchors))) == 395,
          "shipped policies share one owner anchor")

# Original 26C62 kernelcache restored from the IPSW for the ABI archive builders.
kernelcache_pin = board.get("ipsw", {}).get("kernelcache_sha256", "")
check(len(kernelcache_pin) == 64, "board.toml [ipsw] kernelcache_sha256 pin")
for fixture in sorted((scripts_dir / "abi-26C62").glob("*.json")):
    check(kernelcache_pin in fixture.read_text(), f"ABI fixture {fixture.name} pins the original kernelcache")
for builder in ("build_pad_pmgr.py", "build_pad_watchdog.py"):
    check(kernelcache_pin in (scripts_dir / builder).read_text(), f"{builder} pins the original kernelcache")
check((scripts_dir / "prepare_qvanise_kernelcache.py").is_file(), "kernelcache restore script present")
check("prepare_qvanise_kernelcache.py" in (scripts_dir / "build_qvanise_kernel.py").read_text(),
      "build_qvanise_kernel.py restores the original kernelcache")
check("str(tree / \"scripts/build_pad_kernel_support.py\")" in (scripts_dir / "build_qvanise_kernel.py").read_text(),
      "support builder runs from the assembled tree")

# The direct-UFS archive builders run as plain python from build_qvanise_kernel.py,
# so they need the profile object target in their environment; the storage builder
# must also rewrite the upstream legacy UFS path and drop files qvanise does not ship.
kernel_entry = (scripts_dir / "build_qvanise_kernel.py").read_text()
support_builder = (scripts_dir / "build_pad_kernel_support.py").read_text()
check("UNIXNU_XNU_ARCH=arch" in kernel_entry and "UNIXNU_IOS_VERSION=ios_version" in kernel_entry,
      "build_qvanise_kernel.py exports the profile arch and iOS deployment")
check("setdefault(\"UNIXNU_XNU_ARCH\", \"arm64e\")" in support_builder
      and "setdefault(\"UNIXNU_IOS_VERSION\", \"27.0\")" in support_builder,
      "build_pad_kernel_support.py defaults the arm64e iOS 27 audit target")
storage_builder = (scripts_dir / "build_pad_source_storage.py").read_text()
# The signed root policies ship as scripts/policies/macos-27.3-<build>; a default
# naming another build silently falls back to the wrong policy headers.
check('os.environ.get("UNIXNU_IPSW_BUILD", "26C62")' in storage_builder,
      "storage builder defaults the root-policy build to the pinned 26C62 baseline")
kernel_support = (DEVICE / "kits/qvanise/KernelSupport.c").read_text()
check("ufs_old = \"device / 'drivers/ShengUfs/NativeUfs.cpp'\"" in storage_builder
      and "ufs_source / 'NativeUfs.cpp'" in storage_builder,
      "storage builder rewrites the UFS driver path into the qvanise view")
check('entry, "               device_source(\'SourceRootBinding.cpp\'),")' in storage_builder,
      "storage builder drops the isolated-root and reset sources from the composition")
check("upstream_dpu = \"native_ufs_dpu_writeback\" in driver_source" in storage_builder
      and "if name == \"PadDpuWbMap.inc\" and upstream_dpu:" in storage_builder,
      "storage builder skips the legacy DPU writeback overlay on the upstream driver")
check("gPoisonLatched" in storage_builder and "gPadPoisonCaptured" in storage_builder,
      "storage builder retires the legacy poison snapshot print on the upstream latch")
check("-Wno-deprecated-volatile" in storage_builder
      and "-Wno-missing-designated-field-initializers" in storage_builder
      and "-Wno-unused-but-set-global" in storage_builder
      and "-Wno-error" in storage_builder,
      "storage builder silences the clang 24 upstream diagnostics")
check("Review the upstream storage compile failure path" in storage_builder
      and "compile failed: " in storage_builder,
      "storage builder surfaces compile errors from the upstream recipe")
check("Review the upstream storage output directory" in storage_builder
      and "qvanise-source-storage" in storage_builder,
      "storage builder writes the archive under the qvanise kernel link directory")
check("s" + "heng_system_sleeping" in kernel_support and "s" + "heng_sched_has_active_gpu_render" in kernel_support,
      "kernel support restores the upstream ArmCpu fallback symbol names")
check("QVANISE_STAGE1_WEAK" in kernel_support
      and "qvanise_pogo_report" in kernel_support and "qvanise_wifi_sysctl_report" in kernel_support
      and "qvanise_shared_va_size" in kernel_support and "qvanise_upl_range_summary" in kernel_support,
      "kernel support carries weak Stage-1 fallbacks for Stage-2 board services")
check("native_owner_root_accepted" in kernel_support and "native_owner_root_mount_device" in kernel_support,
      "kernel support carries weak Stage-1 fallbacks for the owner-root globals")
check(all(name in kernel_support for name in ("native_legacy_stage", "native_adreno_stall_capture_status",
        "armcpu_wdt_armed", "armcpu_spi_set_1ofn", "native_gpu_addon_stage")),
      "kernel support carries weak Stage-1 fallbacks for the display/GPU and ArmCpu diagnostic hooks")
check(all(name in kernel_support for name in ("arm64_platform_sleep_hook", "armcpu_emergency_reset",
        "armcpu_pad_sgi_probe", "armcpu_sleep_get_wake_after", "armcpu_sleep_set_wake_after")),
      "kernel support carries weak Stage-1 fallbacks for the ArmCpu sleep/reset hooks")
board_series = board["kernel"].get("patch_series", [])
check("device:patches/xnu/series" in board_series and "device:patches/xnu/edge-series" in board_series,
      "board.toml applies the device and edge XNU series")
check("build_pad_armcpu.py" in board["kernel"]["archives"] and "component:ArmCpu" not in board["kernel"]["archives"]
      and board["kernel"].get("embedded_components", {}).get("ArmCpu") == "build_pad_armcpu.py",
      "board.toml builds ArmCpu through the qvanise SPI-IPI overlay")
armcpu_overlay = (DEVICE / "patches/armcpu/qvanise-spi-ipi-routes.patch").read_text()
check("qvanise_sleep_can_collapse" in armcpu_overlay and "armcpu_wdt_armed" in armcpu_overlay,
      "armcpu overlay carries the deep-sleep and watchdog hooks")
check(all(name in kernel_support for name in ("qvanise_sleep_can_collapse", "qvanise_sleep_can_wait",
        "qvanise_bcast_sleep_irq", "qvanise_bcast_sleep_arm", "qvanise_bcast_sleep_disarm")),
      "kernel support carries weak Stage-1 fallbacks for the ArmCpu deep-sleep hooks")
check("__attribute__((weak)) int native_ufs_store_readv" in kernel_support,
      "KernelSupport native_ufs_store_readv stays weak so the ShengUfs definition wins")
check('CONFIG_XNU_CRYPTO_BOOTSTRAP="source"' in (DEVICE / "configs/qvanise_macos_defconfig").read_text(),
      "defconfig selects the source crypto provider that defines source_corecrypto14 symbols")
package_kernel_support = (DEVICE / "package/KernelSupport.c").read_text()
kit_kernel_support = kernel_support.split("\n", 2)[2] if kernel_support.startswith("// qvanise kernel-support") else kernel_support
check(package_kernel_support == kit_kernel_support,
      "package/KernelSupport.c and kits/qvanise/KernelSupport.c stay byte-identical")
check("qvanise_pogo_get_power(int32_t *out) {" in package_kernel_support
      and "qvanise_pogo_pad_inject(const uint8_t *buf, size_t len) {" in package_kernel_support,
      "package KernelSupport defines the Pogo weak fallbacks used by its own sysctls")
direct_data = (DEVICE / "package/DirectUfsData.inc").read_text()
check(direct_data.count("if (n > 0 && static_cast<size_t> (n) < size && __atomic_load_n (&gPadPoisonCaptured") == 1
      and (DEVICE / "package/PadDpuWbMap.inc").is_file(),
      "legacy DPU and poison overlays are present for the old-driver path")
boot_trace_text = (DEVICE / "package/PadUfsBootTrace.inc").read_text()
check("#if defined(XNU_PAD_A750_GRAPHICS)\nstatic uint32_t padWatchdogGpuLastDone = 0;" in boot_trace_text
      and "#if defined(XNU_PAD_A750_GRAPHICS)\nstatic PadBootTraceSample padGpuHangSample;" in boot_trace_text
      and "#if defined(XNU_PAD_A750_GRAPHICS)\nstatic unsigned padGpuHangTraceCount;" in boot_trace_text,
      "boot trace guards the graphics-only counters")
for name in ("SourceStorage.cpp", "SourceRootPolicies.cpp", "SourceRootBinding.cpp"):
    check((DEVICE / "package" / name).is_file(), f"package/{name} present for the storage composition")
upstream_storage = UNIXNU / "scripts/build-sheng-source-storage.py"
if upstream_storage.is_file():
    upstream_text = upstream_storage.read_text()
    check("device_source('SourceIsolatedRoot.cpp')" not in upstream_text
          and "device_source('BootLog.c')" in upstream_text
          and "device_source('BootReset.c')" in upstream_text
          and "boot_log_defaults = out / 'BootLogDefaults.c'" in upstream_text
          and "ufs_source = device / 'drivers/ShengUfs/NativeUfs.cpp'" in upstream_text,
          "upstream storage composition matches the qvanise patch anchors")

prelink = board["kernel"]["prelink"]
check(prelink.get("tool") == "scripts/prelink_pad_kernel.py" and (DEVICE / prelink["tool"]).is_file(),
      "board.toml [kernel.prelink] tool resolves to scripts/prelink_pad_kernel.py")
check(prelink.get("kernelcache_sha256") == board["ipsw"].get("kernelcache_sha256")
      and re.fullmatch(r"[0-9a-f]{64}", prelink.get("kernelcache_sha256", "")) is not None
      and "REPLACE_WITH" not in prelink.get("kernelcache_sha256", ""),
      "board.toml [kernel.prelink] pins the original 26C62 kernelcache sha256")
check(re.fullmatch(r"com\.apple\.driver\.AppleMobileFileIntegrity=0x[0-9a-f]+",
                   prelink.get("early_security_init", "")) is not None,
      "board.toml [kernel.prelink] pins the original AMFI early security initializer")
defconfig_text = (DEVICE / "configs/qvanise_macos_defconfig").read_text()
extra_cflags_match = re.search(r'CONFIG_XNU_EXTRA_CFLAGS="([^"]*)"', defconfig_text)
extra_cflags = extra_cflags_match.group(1).split() if extra_cflags_match else []
check("-DXNU_BOARD_QVANISE=1" in extra_cflags,
      "defconfig passes the XNU_BOARD_QVANISE=1 board selector")
check("-DXNU_ARM64_16K_PAGES=1" in extra_cflags and "-DXNU_PAD_DIRECT_UFS=1" in extra_cflags,
      "defconfig keeps the 16 KiB and direct-UFS selectors")
native_16k = (DEVICE / "patches/xnu/qvanise-native-16k.patch").read_text()
check("$(filter -DXNU_BOARD_QVANISE=1,$(CFLAGS_EXTRA))" in native_16k,
      "qvanise-native-16k.patch forwards the board selector into SFLAGS_GEN")
prelink_text = (DEVICE / "scripts/prelink_pad_kernel.py").read_text()
check('"XNU_BOARD_QVANISE=1" not in board_defines' in prelink_text,
      "prelink guard verifies the same board selector as the defconfig")
for series_name in ("series", "edge-series"):
    series_path = DEVICE / "patches/xnu" / series_name
    listed = [line.strip() for line in series_path.read_text().splitlines()
              if line.strip() and not line.startswith("#")]
    check(bool(listed), f"patches/xnu/{series_name} lists board patches")
    for patch_name in listed:
        check((DEVICE / "patches/xnu" / patch_name).is_file(),
              f"patches/xnu/{patch_name} present")

kc_image = (DEVICE / "tools/xnuprelink/kc_image.py").read_text()
check("raise ValueError('Chained fixup imports are not supported')" in kc_image,
      "pinned prelink kit still rejects chained fixup imports")
check("self.describe_chained_imports()" in kc_image,
      "pinned prelink kit reports the import table before rejecting it")
check("def describe_chained_imports" in kc_image,
      "pinned prelink kit ships the import diagnostic")

# In-kernel objects must reference the Stage-1 fallbacks without weak_import:
# ld64 keeps a cross-object weak_import reference as a chained weak-lookup bind,
# and the pinned prelink kit rejects a native kernel with any import.
stage1_plain_refs = (
    "qvanise_sleep_can_collapse", "qvanise_sleep_can_wait", "qvanise_bcast_sleep_irq",
    "qvanise_bcast_sleep_arm", "qvanise_bcast_sleep_disarm", "qvanise_backlight_report",
    "qvanise_bluetooth_report", "qvanise_board_clock_report", "qvanise_capture_console_state",
    "qvanise_capture_scanout", "qvanise_charger_report", "qvanise_display_power_report",
    "qvanise_framebuffer_mode_report", "qvanise_gop_asleep", "qvanise_pmic_report",
    "qvanise_power_button_report", "qvanise_wifi_is_up",
)
kernel_objects = (("package/PadUfsBootTrace.inc", boot_trace_text),
                  ("patches/armcpu/qvanise-spi-ipi-routes.patch", armcpu_overlay))
for name in stage1_plain_refs:
    for label, text in kernel_objects:
        weak = [line.strip() for line in text.splitlines() if name in line and "weak_import" in line]
        check(not weak, f"{label} references {name} without weak_import", str(weak[:1]))
    check(any(line.strip().startswith("QVANISE_STAGE1_WEAK") and name in line
              for line in package_kernel_support.splitlines()),
          f"package KernelSupport keeps the Stage-1 fallback for {name}")

# The runner must report the real prelink record instead of globbing device/out,
# which does not exist and made the reporting step fail under `set -o pipefail`.
workflow_text = (DEVICE / ".github/workflows/qvanise-macos-stage1.yml").read_text()
check("python3 scripts/report_prelink_values.py" in workflow_text,
      "workflow reports the prelink result through scripts/report_prelink_values.py")
check("find out build" not in workflow_text,
      "workflow no longer globs the non-existent device/out and device/build")
report_text = (DEVICE / "scripts/report_prelink_values.py").read_text()
check("qvanise/*/qvanise_macos/kernel/kernel.json" in report_text,
      "prelink report reads the record next to the prelinked kernel.macho")
check('spec["kernelcache_sha256"]' in report_text,
      "prelink report cross-checks the board.toml [kernel.prelink] kernelcache pin")
check("mapping_complete" in report_text,
      "prelink report fails on unresolved closure references")


# The Data-image wrapper must match the upstream seed tool's real interface: it takes
# the account as JSON on stdin (--user-stdin), has no --password-stdin, and emits a
# packed seed whose logical size, not the file size, is the 82 GiB check.
data_wrapper = (DEVICE / "scripts/build_qvanise_data_image.py").read_text()
check('cmd.append("--password-stdin")' not in data_wrapper,
      "data wrapper does not pass the nonexistent --password-stdin to the seed tool")
check('"--user-stdin"' in data_wrapper,
      "data wrapper hands the account to the seed tool as JSON on stdin")
check('"--user", args.user' not in data_wrapper,
      "data wrapper never places the account in the seed tool's argv")
check("packed_ramdisk.inspect" in data_wrapper,
      "data wrapper verifies the packed seed it produced")
check("Data seed logical size" in data_wrapper,
      "data wrapper checks the seed's logical size")
check("image.stat().st_size != args.gib << 30" not in data_wrapper,
      "data wrapper does not demand a raw 82 GiB file from the packed seed")
check('"--skip-setup", action="store_true"' in data_wrapper,
      "data wrapper exposes --skip-setup")
check('"--auto-login", action="store_true"' in data_wrapper,
      "data wrapper exposes --auto-login")
check("--skip-setup --auto-login" in workflow_text,
      "workflow asks the Data seed for skip-setup and auto-login")


# Stage-2 direct-UFS storage kernel/payload adaptations (offline-verified before dispatch).
stage2_kernel = (scripts_dir / "build_pad_storage_kernel.py").read_text()
stage2_payload = (scripts_dir / "build_pad_storage_payload.py").read_text()
stage2_args = (scripts_dir / "qvanise_kernel_args.py").read_text()
display_build = (scripts_dir / "build_pad_display.py").read_text()
display_ref = (scripts_dir / "prepare_pad_display_reference.py").read_text()
identity = (scripts_dir / "pad_adt_identity.py").read_text()
clock_cal = (scripts_dir / "calibrate_pad_clock.py").read_text()
preflight_builder = (scripts_dir / "qvanise_build_preflight.py").read_text()
hardware = load_toml(DEVICE / "qvanise-hardware.json") if False else __import__("json").loads((DEVICE / "qvanise-hardware.json").read_text())
check(len(hardware.get("cpus", [])) == 8, "qvanise-hardware.json lists the 8 live CPU cores")
check('"cpus": src["cpus"]' in preflight_builder, "hardware evidence carries the CPU list")
check(board.get("device_tree", {}).get("source") == "device:private/evidence/qvanise.dts",
      "board.toml uses the private qvanise device tree")
check(board.get("payload", {}).get("runtime", {}).get("boot_shims") is False,
      "direct-UFS runtime disables the iPhone boot shims")
check("STAGE2_OMIT_PREFIXES" in stage2_args and "len(line) > 1000" in stage2_args,
      "Stage-2 storage args are bounded below the 1000-byte command line limit")
check('if "component:ArmCpu" in archives:' in stage2_kernel
      and 'libQvaniseSourceStorage.a" not in extra_archives' in stage2_kernel
      and 'display_path(linked["output"])' in stage2_kernel,
      "storage kernel builder tolerates the qvanise board and multi-repo output paths")
check("from qvanise_kernel_args import stage2_storage_args" in stage2_payload
      and "range(1004, 1004 + opts.cpu_limit)" in stage2_payload
      and "if root_image.is_file():" in stage2_payload,
      "Stage-2 payload filters args, checks SPI base 1004 and tolerates a missing local root image")
check('if re.fullmatch(r"[0-9A-Z]{8,16}", raw):' in identity,
      "ADT identity accepts the 16-character QVANISE serial")
check("before == after and counter > 0" in clock_cal,
      "clock calibration tolerates host/device clock skew")
check("vma2macosap" in display_ref and "abi-{build}" in display_ref
      and "legacy-display-{build}" in display_ref and "compression_tool" in display_ref
      and 'ROOT / "out/build/ipsw" / build / "oracle-vma2"' in display_ref,
      "display oracle reference is build-parametric and host-portable")
check("donor_kit =" in display_build and "donor_eth_class =" in display_build
      and "modern_llvm" in display_build,
      "display builder matches the private donor script")
check("SoftwareAesProbe.cpp" in workflow_text and "dosfstools" in workflow_text
      and "build_stage2:" in workflow_text
      and "python3 scripts/build_pad_storage_kernel.py --direct-ufs" in workflow_text
      and "python3 scripts/build_pad_storage_payload.py --direct-ufs" in workflow_text
      and "stage2-inputs/device.json" in workflow_text and "unixnu-boot.fat" in workflow_text,
      "workflow wires the opt-in Stage-2 kernel, runtime and payload steps")
# NativeHidInput.cpp is staged into tree/build/qvanise-touch-hid, outside package/.
touch_hid_build = (scripts_dir / "pad_touch_hid_build.py").read_text()
check((DEVICE / "package/Nt01SensorValue.h").is_file()
      and (DEVICE / "package/Nt01AlsDescriptor.h").is_file(),
      "package ships self-contained Nt01SensorValue.h and Nt01AlsDescriptor.h")
check(("Nt01SensorValue.h") in touch_hid_build and "../../package/Nt01SensorValue.h" in touch_hid_build,
      "touch HID builder rewrites ../../package/Nt01SensorValue.h to the -I package path")

# Stage-2 storage link closure: legacy hook names map to KernelSupport.c stubs and
# unlinked provider hooks carry hidden weak defaults compiled into the display archive.
check('legacy_hook = f"{donor_kit}_{hook_suffix}"' in display_build
      and 'display_source.replace(legacy_hook, f"qvanise_{hook_suffix}")' in display_build,
      "display builder maps legacy hook names to KernelSupport qvanise_ stubs")
for hook_suffix in ("backlight_set_level", "display_standby_mmio_ready", "display_standby_notify",
                    "display_standby_wait_awake", "dpu_vblank_arm", "dpu_vblank_last_abs",
                    "dpu_vblank_register", "gpu_note_display_wait"):
    check(f'"{hook_suffix}"' in display_build, f"legacy display hook mapped: {hook_suffix}")
for weak_symbol in ("native_adreno_arm_display_watch", "native_adreno_both_rings_fences",
                    "native_adreno_disarm_display_watch", "native_adreno_method_stats",
                    "native_adreno_register_display_wake", "native_adreno_ring_done_lockfree",
                    "native_adreno_scanout_released", "native_adreno_surface_fence",
                    "nt01_sensor_snapshot", "padPlatformLock", "qvanise_alias_writes",
                    "qvanise_backlight_power", "qvanise_backlight_service_start", "qvanise_backlight_step",
                    "qvanise_dpu_concurrent_wb", "qvanise_dpu_proofs", "qvanise_dpu_reuse_layout",
                    "qvanise_gpu_busy_pct", "qvanise_manifest_diag", "qvanise_pages_uncached",
                    "qvanise_pogo_start", "qvanise_pogo_uart_write", "qvanise_pogo_wireless_pad_update",
                    "qvanise_query_ubwc_surface", "qvanise_retain_ubwc_companion", "qvanise_scanout_released",
                    "qvanise_scanout_waits", "qvanise_set_dpu_scanout_slot", "qvanise_surface_fences",
                    "qvanise_touch_power_connected", "qvanise_ubwc_companion_matches", "qvanise_ubwc_table_stats",
                    "padUpdateQupSerialVotes", "Stage2WeakDefaults.cpp"):
    check(weak_symbol in display_build, f"Stage-2 weak default compiled for {weak_symbol}")

opt_gpu_pos = display_build.find('namespace["compile_cpp"](optional, out / "optional-gpu.o")')
opt_gpu_append_pos = display_build.find('objects.append(out / "optional-gpu.o")', opt_gpu_pos)
ar_pos = display_build.find('"ar", "rcs", archive, *objects')
check(opt_gpu_pos != -1 and opt_gpu_append_pos > opt_gpu_pos and ar_pos > opt_gpu_append_pos,
      "optional-gpu.o is appended to libGopFramebuffer.late.a objects before ar rcs")

board_spec = (DEVICE / "board.toml").read_text()
check('pmgr_symbol = "_qvanise_pmgr_run"' in board_spec,
      "board.toml [payload] sets pmgr_symbol to the board PMGR entry _qvanise_pmgr_run")
payload_script = (scripts_dir / "build_pad_storage_payload.py").read_text()
check('(b"darwinboot-memory-size", owned_window, high - upper_start)' in payload_script,
      "direct_adt matches darwinboot-memory-size against owned_memory_size before replacement")

storage_kernel_script = (scripts_dir / "build_pad_storage_kernel.py").read_text()
pmgr_build_script = (scripts_dir / "build_pad_pmgr.py").read_text()
ef_pos = storage_kernel_script.find('extra_flags += " -DXNU_QVANISE_PMGR=1"')
ef_write = storage_kernel_script.find('json.dumps(extra_flags)')
ea_pos = storage_kernel_script.find('extra_archives += " -Wl,-force_load," + pmgr_archive')
ea_write = storage_kernel_script.find('json.dumps(extra_archives)')
check(ef_pos != -1 and 0 < ef_write - ef_pos < 1200 and 'config.get("XNU_QVANISE_PMGR")' not in storage_kernel_script
      and ea_pos != -1 and 0 < ea_write - ea_pos < 500,
      "storage kernel adds XNU_QVANISE_PMGR and qvanise PMGR archive before writing .config")
check('replace(legacy_macro, "XNU_QVANISE_PMGR")' in pmgr_build_script
      and ".cache/xnu-work/bsd/kern/bsd_init.c" in pmgr_build_script
      and "bsd_init.o" in pmgr_build_script,
      "PMGR builder rewires bsd_init.c to qvanise_pmgr_run and invalidates bsd_init.o")

check("HIDDriverKit/IOHIDDevice.h" in workflow_text
      and "xcrun --sdk macosx --show-sdk-path" in workflow_text
      and "MacOSX27.2.sdk" in workflow_text,
      "workflow prepares the macOS SDK HID interface cache by symlink")

print(f"CI_PREFLIGHT checks={checks} pass={checks - len(failures)} fail={len(failures)}")
for f in failures:
    print("  FAIL:", f)
sys.exit(1 if failures else 0)
