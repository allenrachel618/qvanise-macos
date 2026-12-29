#!/usr/bin/env python3
"""Report the runner-side prelink result of the qvanise 16 KiB direct-UFS kernel.

`unixnu build kernel` writes the prelinked candidate and its record to
$UNIXNU_ROOT/out/qvanise/<profile>/qvanise_macos/kernel/. This script reads that
record, re-hashes the candidate, cross-checks the values board.toml
[kernel.prelink] is qualified against, and writes a small JSON summary into
logs/ so the CI artifact carries it. Text/JSON only; no private input is read
or printed.
"""
import hashlib
import json
import os
import sys
import tomllib
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
UNIXNU = Path(os.environ.get("UNIXNU_ROOT", (DEVICE / "../../UniXNU").resolve()))


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def total(sites):
    return sum(sum(targets.values()) for targets in sites.values())


def main():
    found = sorted((UNIXNU / "out").glob("qvanise/*/qvanise_macos/kernel/kernel.json"))
    if not found:
        print(f"no prelink record under {UNIXNU / 'out'}/qvanise/*/qvanise_macos/kernel", file=sys.stderr)
        return 1
    # A restored cache can hold a record of an earlier run; only the newest one
    # belongs to this build, so stale entries are reported and not validated.
    records = [max(found, key=lambda path: path.stat().st_mtime)]
    for stale in found:
        if stale not in records:
            print(f"skipping older prelink record {stale}")
    with (DEVICE / "board.toml").open("rb") as handle:
        spec = tomllib.load(handle)["kernel"]["prelink"]
    summaries = []
    for record_path in records:
        record = json.loads(record_path.read_text())
        candidate = record_path.with_suffix(".macho")
        if not candidate.is_file():
            print(f"prelink record without candidate: {record_path}", file=sys.stderr)
            return 1
        digest = sha256_file(candidate)
        recorded = record.get("candidate_sha256")
        if recorded and recorded != digest:
            print(f"candidate sha256 mismatch: record {recorded}, file {digest}", file=sys.stderr)
            return 1
        inputs = record.get("inputs", {})
        kernelcache = inputs.get("kernelcache_sha256")
        if kernelcache and kernelcache != spec["kernelcache_sha256"]:
            print("prelink used another kernelcache than board.toml [kernel.prelink] pins: "
                  f"{kernelcache}", file=sys.stderr)
            return 1
        summary = {
            "kernel_macho": str(candidate),
            "kernel_macho_sha256": digest,
            "kernel_macho_bytes": candidate.stat().st_size,
            "record": str(record_path),
            "format": record.get("format"),
            "page_size": record.get("page_size"),
            "mapping_complete": record.get("mapping_complete"),
            "unresolved_closure_references": total(record.get("missing", {})),
            "stubbed_functions": total(record.get("stubbed", {})),
            "closure_members": len(record.get("closure") or []),
            "collection_base": record.get("collection_base"),
            "collection_slide": record.get("collection_slide"),
            "native_link_address": record.get("native_link_address"),
            "early_security_init": record.get("early_security_init"),
            "inputs": inputs,
            "runtime_qualified": record.get("runtime_qualified"),
            "loadable": record.get("loadable"),
        }
        summaries.append(summary)
        print(f"== {candidate}")
        for key in ("kernel_macho_sha256", "kernel_macho_bytes", "format", "page_size",
                    "mapping_complete", "unresolved_closure_references", "stubbed_functions",
                    "closure_members", "collection_base", "collection_slide",
                    "native_link_address", "early_security_init", "runtime_qualified", "loadable"):
            print(f"  {key}: {summary[key]}")
        print(f"  board.toml [kernel.prelink] kernelcache_sha256: {spec['kernelcache_sha256']}")
        print(f"  prelink input kernelcache_sha256: {kernelcache}")
    if any(not item["mapping_complete"] for item in summaries):
        print("prelink candidate has unresolved closure references", file=sys.stderr)
        return 1
    out = DEVICE / "logs/prelink-report.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({"board_prelink": spec, "candidates": summaries}, indent=2) + "\n")
    print(f"wrote {out}")
    print("PRELINK_REPORT_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
