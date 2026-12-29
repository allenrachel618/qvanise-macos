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
    if ref in ("package", "scripts"):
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

print(f"CI_PREFLIGHT checks={checks} pass={checks - len(failures)} fail={len(failures)}")
for f in failures:
    print("  FAIL:", f)
sys.exit(1 if failures else 0)
