#!/usr/bin/env bash
# Poll the latest qvanise-macos-stage1 run, auto-retry GitHub's no-runner
# 15-minute platform cancellation (bounded), then capture metadata and log.
# Reads the local token file inside WSL; never prints the token.
set -uo pipefail
REPO=allenrachel618/qvanise-macos
WORK=/home/rog/projects/macos-qvanise/qvanise-macos
DESK=/mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/logs
mkdir -p "$DESK"
T="$(tr -d '\r\n' < /mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/private/gh-token.txt)"
export GH_TOKEN="$T"
MAX_ATTEMPTS=4
# First 16 min covers GitHub's ~15-minute no-runner platform cancellation
# window at 30s granularity; afterwards switch to 3-minute polling.
FAST_POLLS=32       # 32 x 30s = 16 min
POLLS_PER_ATTEMPT=60 # 16 min fast + 28 x 180s = ~100 min per attempt
POLL_INTERVAL=180

is_no_runner_cancel() {
  local run_id="$1"
  python3 - "$run_id" <<'PY'
import json, subprocess, sys
run_id = sys.argv[1]
repo = "allenrachel618/qvanise-macos"
jobs = json.loads(subprocess.check_output(
    ["gh", "api", f"repos/{repo}/actions/runs/{run_id}/jobs"], text=True))["jobs"]
if len(jobs) != 1:
    sys.exit(1)
j = jobs[0]
if j.get("conclusion") != "cancelled" or j.get("steps") or j.get("runner_name"):
    sys.exit(1)
try:
    timing = json.loads(subprocess.check_output(
        ["gh", "api", f"repos/{repo}/actions/runs/{run_id}/timing"], text=True))
except Exception:
    sys.exit(1)
billable = timing.get("billable", {}).get("MACOS", {}).get("total_ms", 0)
sys.exit(0 if billable == 0 else 1)
PY
}

for attempt in $(seq 1 "$MAX_ATTEMPTS"); do
  RUN_ID="$(gh run list --repo "$REPO" --limit 1 --json databaseId --jq '.[0].databaseId')"
  echo "ATTEMPT=$attempt WATCHING_RUN=$RUN_ID"
  STATUS="queued"; CONCLUSION=""
  for i in $(seq 1 "$POLLS_PER_ATTEMPT"); do
    STATE="$(gh run view "$RUN_ID" --repo "$REPO" --json status,conclusion 2>/dev/null || true)"
    STATUS="$(printf '%s' "$STATE" | python3 -c 'import sys,json; d=json.load(sys.stdin); print(d.get("status",""))' 2>/dev/null || true)"
    CONCLUSION="$(printf '%s' "$STATE" | python3 -c 'import sys,json; d=json.load(sys.stdin); print(d.get("conclusion",""))' 2>/dev/null || true)"
    echo "poll $i status=$STATUS conclusion=$CONCLUSION"
    if [ "$STATUS" != "in_progress" ] && [ "$STATUS" != "queued" ] && [ -n "$STATUS" ]; then
      break
    fi
    if [ "$i" -le "$FAST_POLLS" ]; then
      sleep 30
    else
      sleep "$POLL_INTERVAL"
    fi
  done
  if [ "$CONCLUSION" = "success" ]; then
    echo "RUN_SUCCEEDED=$RUN_ID"
    break
  fi
  if [ "$CONCLUSION" = "failure" ] && is_no_runner_cancel "$RUN_ID"; then
    echo "NO_RUNNER_CANCEL_DETECTED=$RUN_ID billable_ms=0"
    if [ "$attempt" -lt "$MAX_ATTEMPTS" ]; then
      echo "AUTO_REDISPATCH after no-runner cancel"
      bash "$WORK/scripts/run_with_local_token.sh" --dispatch-kernel >/dev/null
      sleep 15
      continue
    fi
  fi
  break
done

FINAL_RUN="$(gh run list --repo "$REPO" --limit 1 --json databaseId --jq '.[0].databaseId')"
echo "FINAL_RUN=$FINAL_RUN"
gh run view "$FINAL_RUN" --repo "$REPO" --json databaseId,status,conclusion,displayTitle,createdAt > "$DESK/ci-run.json"
gh api "repos/$REPO/actions/runs/$FINAL_RUN/timing" > "$DESK/ci-timing.json" 2>/dev/null || true
gh run view "$FINAL_RUN" --repo "$REPO" --log > "$DESK/ci-run.log" 2>"$DESK/ci-run.log.err" || true
echo "CI_LOG_SAVED lines=$(wc -l < "$DESK/ci-run.log")"
if grep -q '"success"' "$DESK/ci-run.json"; then exit 0; else exit 1; fi
