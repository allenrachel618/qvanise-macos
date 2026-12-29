#!/usr/bin/env python3
"""Push local HEAD tree to the private GitHub repo via api.github.com REST API.

Fallback when github.com:443 git transport is unstable. Compares the local git
tree directly against the remote tree (so API-created commits that do not exist
in the local object store are handled cleanly), then creates blobs/tree/commit
and updates refs/heads/main. Never prints GH_TOKEN.
"""
import base64
import json
import os
import subprocess
from pathlib import Path

WORK = Path("/home/rog/projects/macos-qvanise/qvanise-macos")
OWNER = os.environ.get("GH_OWNER", "allenrachel618")
REPO = os.environ.get("GH_REPO", "qvanise-macos")
API = f"repos/{OWNER}/{REPO}"


def gh(method, endpoint, payload=None):
    cmd = ["gh", "api", "-X", method, f"{API}/{endpoint}"]
    if payload is not None:
        cmd += ["--input", "-"]
    out = subprocess.run(cmd, input=json.dumps(payload) if payload is not None else None,
                         text=True, capture_output=True)
    if out.returncode != 0:
        raise SystemExit(f"gh api {method} {endpoint} failed: {out.stderr.strip()}")
    return json.loads(out.stdout) if out.stdout.strip() else {}


def git(*args):
    return subprocess.check_output(["git", "-C", str(WORK), *args], text=True).strip()


def local_tree():
    out = {}
    for line in git("ls-tree", "-r", "HEAD").splitlines():
        meta, path = line.split("\t", 1)
        mode, typ, sha = meta.split()
        if typ == "blob":
            out[path] = (mode, sha)
    return out


def main():
    remote = gh("GET", "commits/main")
    remote_sha = remote["sha"]
    remote_tree_sha = remote["commit"]["tree"]["sha"]
    remote_entries = gh("GET", f"git/trees/{remote_tree_sha}?recursive=1")["tree"]
    remote_map = {e["path"]: (e["mode"], e["sha"]) for e in remote_entries if e["type"] == "blob"}
    local_map = local_tree()
    if remote_map == local_map:
        print("ALREADY_IN_SYNC", remote_sha[:7])
        return
    entries = []
    for path, (mode, sha) in sorted(local_map.items()):
        if remote_map.get(path) == (mode, sha):
            continue
        data = (WORK / path).read_bytes()
        blob = gh("POST", "git/blobs", {"content": base64.b64encode(data).decode(),
                                        "encoding": "base64"})
        entries.append({"path": path, "mode": mode, "type": "blob", "sha": blob["sha"]})
    for path in sorted(set(remote_map) - set(local_map)):
        entries.append({"path": path, "mode": "100644", "type": "blob", "sha": None})
    tree = gh("POST", "git/trees", {"base_tree": remote_tree_sha, "tree": entries})
    message = git("log", "-1", "--format=%B")
    commit = gh("POST", "git/commits", {"message": message, "tree": tree["sha"],
                                        "parents": [remote_sha]})
    gh("PATCH", "git/refs/heads/main", {"sha": commit["sha"], "force": False})
    print("API_PUSH_OK", commit["sha"][:7], "entries", len(entries),
          "parent", remote_sha[:7], "local", git("rev-parse", "HEAD")[:7])


if __name__ == "__main__":
    main()
