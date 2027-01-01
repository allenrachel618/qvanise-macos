#!/usr/bin/env bash
# Build NT01 user-space helpers for the tablet's macOS (run on macOS / GitHub Actions macos-26).
# Outputs to out/userland/:
#   nt01-rot                     display rotation / mode helper (arm64 macOS)
#   libunixnu_baa_compat.dylib   BAA fallback shim injected into akd/apsd/... (arm64e)
#   NT01AudioHAL.driver/         CoreAudio HAL plugin bundle
#   AudioHALProbe                HAL probe binary
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="${1:-out/userland}"
mkdir -p "$OUT"

echo "=== nt01-rot ==="
clang -arch arm64 -O2 -fobjc-arc -framework Cocoa -framework CoreGraphics \
  tools/nt01-rot.m -o "$OUT/nt01-rot"
codesign -f -s - -i org.unixnu.nt01-rot "$OUT/nt01-rot" >/dev/null

echo "=== libunixnu_baa_compat.dylib ==="
MACSDK=$(xcrun --sdk macosx --show-sdk-path)
clang++ -arch arm64e -target arm64e-apple-macos26.0 -isysroot "$MACSDK" \
  -Os -fobjc-arc -fvisibility=hidden -fstack-protector-strong -Wall -Wextra -Werror \
  -std=c++17 -F "$MACSDK/System/Library/PrivateFrameworks" -F /System/Library/PrivateFrameworks \
  -dynamiclib -install_name /usr/local/lib/libunixnu_baa_compat.dylib \
  -framework Foundation -framework CoreFoundation -weak_framework DeviceIdentity \
  drivers/BaaCompat/BaaCompat.mm -o "$OUT/libunixnu_baa_compat.dylib"
codesign -f -s - -i org.unixnu.baa-compat "$OUT/libunixnu_baa_compat.dylib" >/dev/null
echo "CDHash:"
codesign -dvvv "$OUT/libunixnu_baa_compat.dylib" 2>&1 | grep -E 'CDHash=|Identifier=|Signature=' || true

echo "=== AudioHAL ==="
( cd userland/audio-hal && bash build.sh )
rm -rf "$OUT/NT01AudioHAL.driver"
cp -R userland/audio-hal/build/stage/NT01AudioHAL.driver "$OUT/NT01AudioHAL.driver"
cp userland/audio-hal/build/stage/AudioHALProbe "$OUT/AudioHALProbe"
codesign -f -s - -i org.unixnu.nt01audiohal "$OUT/NT01AudioHAL.driver" >/dev/null 2>&1 || \
  codesign -f -s - "$OUT/NT01AudioHAL.driver"
codesign -f -s - -i org.unixnu.nt01audiohal.probe "$OUT/AudioHALProbe" >/dev/null
for f in "$OUT/NT01AudioHAL.driver" "$OUT/AudioHALProbe"; do
  echo "$f:"
  codesign -dvvv "$f" 2>&1 | grep -E 'CDHash=' || true
done

echo "USERLAND_OK $OUT"
ls -la "$OUT"
