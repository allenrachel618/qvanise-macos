#!/usr/bin/env bash
# Fetch the latest GitHub Actions run log into the local logs/ directory.
# Uses GH_TOKEN from the parent process; never prints tokens or private values.
set -euo pipefail
WORK=/home/rog/projects/macos-qvanise/qvanise-macos
DESK=/mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/logs
REPO="allenrachel618/qvanise-macos"
mkdir -p "$DESK"

RUN_ID="$(gh run list --repo "$REPO" --limit 1 --json databaseId --jq '.[0].databaseId')"
if [ -z "$RUN_ID" ]; then
  echo "ERROR: no workflow runs found for $REPO" >&2
  exit 1
fi
gh run view "$RUN_ID" --repo "$REPO" --json databaseId,status,conclusion,displayTitle,createdAt > "$DESK/ci-run.json"
gh run view "$RUN_ID" --repo "$REPO" --log > "$DESK/ci-run.log"
echo "CI_LOG_SAVED run=$RUN_ID"
echo "ci-run.json: $DESK/ci-run.json"
echo "ci-run.log:  $DESK/ci-run.log ($(wc -l < "$DESK/ci-run.log") lines)"
