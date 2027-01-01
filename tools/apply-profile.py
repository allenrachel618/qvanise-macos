#!/usr/bin/env python3
"""Apply a kernel-args profile (configs/profiles/*.toml) to a UniXNU menu toml.

Profiles are overlays on the v9c baseline stored in board.toml [payload]
kernel_args.  They let one image offer separate desktop / bluetooth / audio
boot entries without duplicating the whole argument list.

Example:
  python3 tools/apply-profile.py --toml boot/unixnu.toml \
      --profile configs/profiles/audio.toml --out out/unixnu-audio.toml
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

try:
    import tomllib
except ModuleNotFoundError:  # pragma: no cover
    tomllib = None


def parse_profile(path: Path) -> dict:
    # tiny TOML subset parser so the tool also works on Python < 3.11
    data = {"remove_args": [], "append_args": [], "title": None, "name": None}
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line or "=" not in line:
            continue
        key, value = [x.strip() for x in line.split("=", 1)]
        if key in ("remove_args", "append_args"):
            items = re.findall(r'"([^"]*)"', value)
            data[key] = items
        elif key in ("title", "name"):
            m = re.match(r'"([^"]*)"', value)
            if m:
                data[key] = m.group(1)
    return data


def parse_args_line(args: str):
    return [t for t in args.split() if t]


def remove_keys(tokens: list[str], keys: list[str]) -> list[str]:
    drop_exact = set(keys)
    drop_names = {k.split("=", 1)[0] for k in keys if "=" in k}
    out = []
    for t in tokens:
        if t in drop_exact:
            continue
        if "=" in t and t.split("=", 1)[0] in drop_names:
            continue
        out.append(t)
    return out


def apply_to_text(text: str, profile: dict, entry_id: str | None) -> tuple[str, str]:
    tokens_remove = profile.get("remove_args", [])
    tokens_append = profile.get("append_args", [])
    lines = text.splitlines()
    current_id = None
    default_id = None
    target_id = entry_id
    # first pass: find [boot] default
    in_boot = False
    for line in lines:
        s = line.strip()
        if s.startswith("["):
            in_boot = s == "[boot]"
            continue
        if in_boot and s.startswith("default"):
            m = re.search(r'"([^"]+)"', s)
            if m:
                default_id = m.group(1)
    if target_id is None:
        target_id = default_id
    changed = None
    out = []
    for line in lines:
        s = line.strip()
        if s == "[[entry]]":
            current_id = None
        elif s.startswith("id") and "=" in s:
            m = re.search(r'"([^"]+)"', s)
            if m:
                current_id = m.group(1)
        elif s.startswith("args") and "=" in s and current_id is not None:
            if target_id is None or current_id == target_id:
                m = re.search(r'"(.*)"', s)
                if m:
                    toks = parse_args_line(m.group(1))
                    toks = remove_keys(toks, tokens_remove)
                    for t in tokens_append:
                        if t.split("=", 1)[0] not in {x.split("=", 1)[0] for x in toks}:
                            toks.append(t)
                    new_args = " ".join(toks)
                    line = f'args = "{new_args}"'
                    changed = new_args
        elif s.startswith("title") and "=" in s and profile.get("title") and current_id is not None:
            if target_id is None or current_id == target_id:
                line = f'title = "{profile["title"]}"'
        out.append(line)
    if changed is None:
        raise SystemExit(f"no xnu entry with args found for entry id {target_id!r}")
    return "\n".join(out) + "\n", changed


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--toml", required=True)
    ap.add_argument("--profile", required=True)
    ap.add_argument("--out", default=None)
    ap.add_argument("--entry", default=None, help="entry id (default: [boot] default)")
    a = ap.parse_args()
    profile = parse_profile(Path(a.profile))
    text = Path(a.toml).read_text(encoding="utf-8")
    new_text, args = apply_to_text(text, profile, a.entry)
    Path(a.out or a.toml).write_text(new_text, encoding="utf-8")
    print(f"profile={profile.get('name')} entry={a.entry or '(default)'} args={args}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
