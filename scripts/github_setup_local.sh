#!/usr/bin/env bash
# qvanise macOS — local GitHub private-repo + Secrets bootstrap.
# Run locally in WSL with your own PAT:  GH_TOKEN=<pat> bash scripts/github_setup_local.sh
# Never prints tokens or private values. Does NOT trigger CI unless --dispatch is passed.
set -euo pipefail

WORK=/home/rog/projects/macos-qvanise/qvanise-macos
PRIV=/home/rog/projects/macos-qvanise/private
OWNER=""
DISPATCH=0
for arg in "$@"; do
  case "$arg" in
    --owner=*) OWNER="${arg#--owner=}" ;;
    --dispatch) DISPATCH=1 ;;
  esac
done

if [ -z "${GH_TOKEN:-}" ]; then
  echo "ERROR: set GH_TOKEN to a PAT with repo + workflow + admin:secrets scope" >&2
  exit 1
fi
if ! command -v gh >/dev/null 2>&1; then
  echo "ERROR: GitHub CLI (gh) is required" >&2
  exit 1
fi
OWNER="${OWNER:-$(gh api user --jq .login)}"
REPO_MACOS="qvanise-macos"
REPO_UNIXNU="UniXNU"
REPO_UEFI="qvanise-uefi"

echo "=== preflight ==="
for f in "$PRIV/unique-chip-id.txt" "$PRIV/evidence/manifest.json" "$WORK/local.toml"; do
  test -f "$f" || { echo "ERROR: missing $f" >&2; exit 1; }
done
grep -q '^private/' "$WORK/.gitignore"
for repo in "$REPO_MACOS" "$REPO_UNIXNU" "$REPO_UEFI"; do
  if gh repo view "$OWNER/$repo" >/dev/null 2>&1; then
    echo "repo exists: $OWNER/$repo"
  else
    gh repo create "$repo" --private --description "qvanise macOS private non-commercial research" || true
    echo "created private repo: $OWNER/$repo"
  fi
done

echo "=== account check ==="
if ! gh api user --jq .login >/dev/null 2>&1; then
  echo "ERROR: GitHub API rejected the token (account may be suspended). Visit https://support.github.com" >&2
  exit 1
fi

echo "=== push qvanise-macos work copy ==="
cd "$WORK"
if [ ! -d .git ]; then git init -b main; fi
git config user.name "${GIT_AUTHOR_NAME:-qvanise-research}"
git config user.email "${GIT_AUTHOR_EMAIL:-qvanise@local}"
git remote remove origin 2>/dev/null || true
# Remote URL never embeds the PAT; authorization is passed per-push via header.
git remote add origin "https://github.com/${OWNER}/${REPO_MACOS}.git"
git add -A
if git diff --cached --quiet; then
  echo "nothing to commit"
else
  git commit -m "qvanise macOS 16 KiB direct-UFS Stage 1 (private research)"
fi
AUTH_HEADER="AUTHORIZATION: basic $(printf 'x-access-token:%s' "$GH_TOKEN" | base64 -w0)"
PUSH_OK=0
for attempt in 1 2 3; do
  if git -c http.version=HTTP/1.1 -c http.extraHeader="$AUTH_HEADER" push -u origin main; then
    PUSH_OK=1
    break
  fi
  echo "push attempt $attempt failed; retrying with HTTP/1.1..."
done
if [ "$PUSH_OK" -ne 1 ]; then
  echo "ERROR: git push failed after 3 attempts (check network/TLS or https://support.github.com)" >&2
  exit 1
fi
cd "$WORK"
git check-ignore -q local.toml && echo "privacy gate: local.toml ignored OK"

echo "=== build private inputs bundle locally ==="
BUNDLE="$PRIV/private-inputs.tar.gz"
tar -czf "$BUNDLE" -C "$WORK" local.toml -C "$PRIV/evidence" .
chmod 600 "$BUNDLE"

echo "=== set Variables and Secrets (values never printed) ==="
gh variable set UNIXNU_REPO --repo "$OWNER/$REPO_MACOS" --body "$OWNER/$REPO_UNIXNU"
gh variable set UEFI_REPO --repo "$OWNER/$REPO_MACOS" --body "$OWNER/$REPO_UEFI"
gh secret set GH_PAT --repo "$OWNER/$REPO_MACOS" < <(printf '%s' "$GH_TOKEN")
gh secret set UNIXNU_UNIQUE_CHIP_ID --repo "$OWNER/$REPO_MACOS" < "$PRIV/unique-chip-id.txt"
gh secret set QVANISE_PRIVATE_INPUTS_B64 --repo "$OWNER/$REPO_MACOS" < <(base64 -w0 "$BUNDLE")

for v in QVANISE_SYSTEM_VOLUME QVANISE_DATA_VOLUME_UUID QVANISE_SEED_USER; do
  if [ -n "${!v:-}" ]; then
    gh variable set "$v" --repo "$OWNER/$REPO_MACOS" --body "${!v}"
  else
    echo "NOTE: $v not set (set manually before dispatch)"
  fi
done
if [ -n "${QVANISE_SEED_PASSWORD:-}" ]; then
  gh secret set QVANISE_SEED_PASSWORD --repo "$OWNER/$REPO_MACOS" < <(printf '%s' "$QVANISE_SEED_PASSWORD")
else
  echo "NOTE: QVANISE_SEED_PASSWORD not set (set manually before dispatch)"
fi

echo "=== verification ==="
for repo in "$REPO_MACOS" "$REPO_UNIXNU" "$REPO_UEFI"; do
  gh repo view "$OWNER/$repo" --json name,isPrivate
done
echo "Secrets configured (names only):"
gh secret list --repo "$OWNER/$REPO_MACOS"

if [ "$DISPATCH" -eq 1 ]; then
  echo "=== dispatch workflow ==="
  gh workflow run qvanise-macos-stage1.yml --repo "$OWNER/$REPO_MACOS" -f build_data_image=true
else
  echo "CI NOT dispatched. Review Settings then run: gh workflow run qvanise-macos-stage1.yml --repo $OWNER/$REPO_MACOS -f build_data_image=true"
fi
