#!/usr/bin/env bash
# qvanise macOS 27.3 (16 KiB direct UFS) — Apple Silicon host setup + build
# Run on a privately rented Apple Silicon Mac mini (macOS 26 + Xcode 26.6).
# Private Apple/vendor inputs are provided at runtime; wipe them before returning the host.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export UNIXNU_ROOT="${UNIXNU_ROOT:-$(cd "$ROOT/../../UniXNU" && pwd)}"
export UNIXNU_PAD_DIRECT_UFS=1

if [ "$(uname -m)" != "arm64" ]; then
  echo "ERROR: Apple Silicon (arm64) Mac required for the arm64e toolchain" >&2
  exit 1
fi
if ! xcodebuild -version 2>/dev/null | grep -q "Xcode 26.6"; then
  echo "ERROR: Xcode 26.6 required (found: $(xcodebuild -version 2>/dev/null | head -1))" >&2
  exit 1
fi
if [ "$(df -g "$ROOT" | awk 'NR==2{print $4}')" -lt 100 ]; then
  echo "ERROR: at least 100 GiB free disk required for Xcode + IPSW cache + build" >&2
  exit 1
fi

if ! command -v brew >/dev/null 2>&1; then
  /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
fi
brew install llvm lld mtools dtc cmake ninja pkgconf bison rustup zstd openssl@3

echo "=== offline preflight ==="
python3 "$ROOT/scripts/verify_qvanise_stage1.py"
python3 "$ROOT/scripts/qvanise_build_preflight.py"
python3 "$ROOT/scripts/build_pad_kernel_support.py" --check
python3 "$ROOT/scripts/build_qvanise_kernel.py" --dry-run

if [ ! -f "$ROOT/local.toml" ]; then
  echo "ERROR: host-only local.toml [upstream_bridge] is required; see local.toml.example" >&2
  exit 1
fi

echo "=== building 16 KiB direct-UFS kernel ==="
python3 "$ROOT/scripts/build_qvanise_kernel.py"
echo "=== next: compute prelink hashes and fill board.toml [kernel.prelink] ==="
