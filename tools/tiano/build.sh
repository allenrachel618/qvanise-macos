#!/bin/sh
# Build TianoCompress (EDK2 BaseTools UEFI/Tiano compressor) from the vendored source.
# Works with any C compiler (cc/gcc/clang) on Linux, macOS or Windows (MSYS2/MinGW).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-cc}
mkdir -p "$HERE/bin"
case "$(uname -s)" in
  Darwin) PLAT=macos-arm64; OUT="$HERE/bin/$PLAT/TianoCompress" ;;
  MINGW*|MSYS*|CYGWIN*) PLAT=windows-x86_64; OUT="$HERE/bin/$PLAT/TianoCompress.exe" ;;
  *) PLAT=linux-x86_64; OUT="$HERE/bin/$PLAT/TianoCompress" ;;
esac
mkdir -p "$HERE/bin/$PLAT"
cd "$HERE"
$CC -O2 -DNO_MSABI_VA_FUNCS \
  -Isrc/Include -Isrc/Include/Common -Isrc/Common -Isrc/TianoCompress -Isrc/MdePkg/Include \
  src/TianoCompress/TianoCompress.c \
  src/Common/EfiCompress.c src/Common/Decompress.c src/Common/Crc32.c \
  src/Common/CommonLib.c src/Common/EfiUtilityMsgs.c src/Common/ParseInf.c src/Common/MemoryFile.c \
  -o "$OUT"
chmod +x "$OUT" 2>/dev/null || true
echo "TianoCompress built: $OUT"
