#!/usr/bin/env bash
# Downloads ONNX Runtime (shared library + C/C++ headers) into
# backend/third_party/onnxruntime, from the official NuGet package, which
# ships prebuilt binaries for Linux, macOS and Windows (x64 + arm64).
# Runs in Git Bash on Windows.
set -euo pipefail

VERSION="${ORT_VERSION:-1.22.0}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$ROOT/backend/third_party/onnxruntime"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

case "$(uname -s)-$(uname -m)" in
  Linux-x86_64)            RID=linux-x64;   LIBS="libonnxruntime.so" ;;
  Linux-aarch64)           RID=linux-arm64; LIBS="libonnxruntime.so" ;;
  Darwin-arm64)            RID=osx-arm64;   LIBS="libonnxruntime.dylib" ;;
  Darwin-x86_64)           RID=osx-x64;     LIBS="libonnxruntime.dylib" ;;
  MINGW*-x86_64|MSYS*-x86_64|CYGWIN*-x86_64) RID=win-x64; LIBS="onnxruntime.dll onnxruntime.lib" ;;
  MINGW*-aarch64|MSYS*-aarch64)            RID=win-arm64; LIBS="onnxruntime.dll onnxruntime.lib" ;;
  *) echo "unsupported platform: $(uname -s)-$(uname -m)" >&2; exit 1 ;;
esac

echo "→ onnxruntime $VERSION ($RID)"
curl -sSfL -o "$TMP/ort.zip" "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/$VERSION/microsoft.ml.onnxruntime.$VERSION.nupkg"
mkdir -p "$DEST/lib" "$DEST/include"
# not every Git Bash comes with unzip; CMake is needed for the build anyway and reads zip files too
if command -v unzip >/dev/null; then
  (cd "$TMP" && unzip -q ort.zip "build/native/include/*" "runtimes/$RID/native/*")
else
  (cd "$TMP" && cmake -E tar xf ort.zip)
fi
for h in onnxruntime_c_api.h onnxruntime_cxx_api.h onnxruntime_cxx_inline.h onnxruntime_float16.h; do
  cp "$TMP/build/native/include/$h" "$DEST/include/"
done
for l in $LIBS; do cp "$TMP/runtimes/$RID/native/$l" "$DEST/lib/"; done
if [ "$LIBS" = libonnxruntime.so ]; then ln -sf libonnxruntime.so "$DEST/lib/libonnxruntime.so.1"; fi
# macOS: programs look the library up by its install name (libonnxruntime.<version>.dylib)
if [ "$LIBS" = libonnxruntime.dylib ]; then
  NAME="$(otool -D "$DEST/lib/libonnxruntime.dylib" | tail -n1 | xargs basename)"
  if [ "$NAME" != libonnxruntime.dylib ]; then ln -sf libonnxruntime.dylib "$DEST/lib/$NAME"; fi
fi
echo "✓ installed to $DEST"
