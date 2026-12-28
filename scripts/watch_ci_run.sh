#!/usr/bin/env bash
# Poll the latest qvanise-macos-stage1 run without requiring Checks: Read,
# then capture its metadata and full log locally. Never prints the token.
set -uo pipefail
REPO=allenrachel618/qvanise-macos
DESK=/mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/logs
mkdir -p "$DESK"
T="$(tr -d '\r\n' < /mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/private/gh-token.txt)"
export GH_TOKEN="$T"
RUN_ID="$(gh run list --repo "$REPO" --limit 1 --json databaseId --jq '.[0].databaseId')"
echo "WATCHING_RUN=$RUN_ID"
for i in $(seq 1 120); do
  STATE="$(gh run view "$RUN_ID" --repo "$REPO" --json status,conclusion 2>/dev/null || true)"
  STATUS="$(printf '%s' "$STATE" | python3 -c 'import sys,json; d=json.load(sys.stdin); print(d.get("status",""))' 2>/dev/null || true)"
  CONCLUSION="$(printf '%s' "$STATE" | python3 -c 'import sys,json; d=json.load(sys.stdin); print(d.get("conclusion",""))' 2>/dev/null || true)"
  echo "poll $i status=$STATUS conclusion=$CONCLUSION"
  if [ "$STATUS" != "in_progress" ] && [ "$STATUS" != "queued" ] && [ -n "$STATUS" ]; then
    break
  fi
  sleep 30
done
gh run view "$RUN_ID" --repo "$REPO" --json databaseId,status,conclusion,displayTitle,createdAt > "$DESK/ci-run.json"
gh run view "$RUN_ID" --repo "$REPO" --log > "$DESK/ci-run.log" 2>"$DESK/ci-run.log.err" || true
echo "CI_LOG_SAVED lines=$(wc -l < "$DESK/ci-run.log")"
if [ "$CONCLUSION" = "success" ]; then exit 0; else exit 1; fi
