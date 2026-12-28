#!/usr/bin/env bash
# Push the local UniXNU HEAD to the private GitHub mirror's main branch.
# Does NOT switch branches or modify the local working tree; never prints the token.
set -euo pipefail
SRC=/home/rog/projects/UniXNU
TOKEN_FILE=/mnt/c/Users/10170/Desktop/ipados27/macos-qvanise/private/gh-token.txt
URL=https://github.com/allenrachel618/UniXNU.git
T="$(tr -d '\r\n' < "$TOKEN_FILE")"
B64="$(printf 'x-access-token:%s' "$T" | base64 -w0)"
AUTH="AUTHORIZATION: basic $B64"
echo "PUSHING_UNIXNU_HEAD=$(git -C "$SRC" rev-parse --short HEAD) -> main (private mirror)"
OK=0
for attempt in 1 2 3; do
  if git -C "$SRC" -c http.version=HTTP/1.1 -c http.lowSpeedLimit=1000 -c http.lowSpeedTime=30 \
       -c http.extraHeader="$AUTH" push "$URL" HEAD:refs/heads/main; then
    OK=1
    break
  fi
  echo "push attempt $attempt failed; retrying..."
done
if [ "$OK" -ne 1 ]; then
  echo "ERROR: UniXNU private mirror push failed" >&2
  exit 1
fi
echo "UNIXNU_MIRROR_OK"
