#!/usr/bin/env bash
# Reads the local token file inside WSL and invokes the bootstrap script.
# Never prints the token.
set -euo pipefail
T="$(tr -d '\r\n' < /mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/private/gh-token.txt)"
export GH_TOKEN="$T"
exec bash /home/rog/projects/macos-qvanise/qvanise-macos/scripts/github_setup_local.sh "$@"
