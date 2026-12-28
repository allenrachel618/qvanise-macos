#!/usr/bin/env bash
# Template for packing host-only private inputs into QVANISE_PRIVATE_INPUTS_B64.
# DO NOT RUN until all inputs are closed; never commit the output or print secrets.
set -euo pipefail
PRIV=/home/rog/projects/macos-qvanise/private
WORK=/home/rog/projects/macos-qvanise/qvanise-macos
OUT="$PRIV/private-inputs.tar.gz"
tar -czf "$OUT" -C "$WORK" local.toml -C "$PRIV/evidence" .
chmod 600 "$OUT"
echo "Prepared $OUT (DO NOT upload to a public repository or paste into chat)."
echo "Base64 Secret value: base64 -w0 \"$OUT\"  (run locally only)"
