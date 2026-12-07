#!/usr/bin/env bash
# Packages the desktop app after it was built (see .github/workflows/desktop.yml):
#
#   cmake -S backend -B backend/build-desktop -DSYNAPSE_DESKTOP=ON -DSYNAPSE_ARCH_FLAGS= -DCMAKE_BUILD_TYPE=Release
#   cmake --build backend/build-desktop --target synapse_desktop --config Release
#   ./scripts/package_desktop.sh <version> <model dir>
#
# Output in dist-desktop/:
#   Linux    synapse_<v>_amd64.deb, synapse-<v>-linux-x64.tar.gz
#   macOS    Synapse-<v>-macos-<arch>.dmg
#   Windows  Synapse-<v>-windows-x64.zip (+ the installer, built by Inno Setup in CI)
set -euo pipefail

VERSION="${1:?version}"
MODEL="${2:?model directory}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/backend/build-desktop"
ORT="$ROOT/backend/third_party/onnxruntime/lib"
OUT="$ROOT/dist-desktop"
rm -rf "$OUT" && mkdir -p "$OUT"

# public/ (frontend), models/<name>/, demo/ – the same layout on every platform
resources() {
  local dest="$1"
  mkdir -p "$dest/models"
  cp -R "$ROOT/frontend/dist" "$dest/public"
  cp -R "$MODEL" "$dest/models/$(basename "$MODEL")"
  cp -R "$ROOT/demo/vault" "$dest/demo"
}

case "$(uname -s)" in
  Linux)
    ARCH="$(dpkg --print-architecture)"
    STAGE="$(mktemp -d)/synapse_${VERSION}_$ARCH"
    install -Dm755 "$BUILD/synapse-desktop" "$STAGE/usr/bin/synapse-desktop"
    patchelf --set-rpath '$ORIGIN/../lib/synapse' "$STAGE/usr/bin/synapse-desktop"
    install -Dm644 "$ORT/libonnxruntime.so" "$STAGE/usr/lib/synapse/libonnxruntime.so.1"
    resources "$STAGE/usr/share/synapse"
    install -Dm644 "$ROOT/backend/desktop/linux/synapse.desktop" "$STAGE/usr/share/applications/synapse.desktop"
    install -Dm644 "$ROOT/backend/desktop/linux/synapse.png" "$STAGE/usr/share/icons/hicolor/512x512/apps/synapse.png"
    mkdir -p "$STAGE/DEBIAN"
    cat > "$STAGE/DEBIAN/control" <<EOF
Package: synapse
Version: $VERSION
Architecture: $ARCH
Maintainer: Synapse <noreply@github.com>
Depends: libwebkit2gtk-4.1-0, libgtk-3-0, libsqlite3-0, libcurl4 | libcurl4t64
Section: education
Priority: optional
Homepage: https://github.com/moritzjh/Synapse
Description: Notes, flashcards and a knowledge graph – local-first
 Write notes in Markdown, turn them into flashcards with spaced repetition
 and see how everything connects. Your notes stay on your computer.
EOF
    dpkg-deb --root-owner-group --build "$STAGE" "$OUT/synapse_${VERSION}_$ARCH.deb"
    tar -C "$STAGE" --exclude=DEBIAN -czf "$OUT/synapse-$VERSION-linux-$( [ "$ARCH" = amd64 ] && echo x64 || echo "$ARCH").tar.gz" usr
    ;;

  Darwin)
    ARCH="$(uname -m)"
    APP="$(mktemp -d)/Synapse.app"
    cp -R "$BUILD/Synapse.app" "$APP"
    resources "$APP/Contents/Resources"
    mkdir -p "$APP/Contents/Frameworks"
    NAME="$(otool -D "$ORT/libonnxruntime.dylib" | tail -n1 | xargs basename)"
    cp "$ORT/libonnxruntime.dylib" "$APP/Contents/Frameworks/$NAME"
    # icon
    ICONSET="$(mktemp -d)/Synapse.iconset"
    mkdir -p "$ICONSET"
    for s in 16 32 128 256 512; do
      sips -z $s $s "$ROOT/backend/desktop/icon.png" --out "$ICONSET/icon_${s}x${s}.png" >/dev/null
      sips -z $((s * 2)) $((s * 2)) "$ROOT/backend/desktop/icon.png" --out "$ICONSET/icon_${s}x${s}@2x.png" >/dev/null
    done
    iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/Synapse.icns"
    # ad-hoc signature (no Apple developer account): first start needs right-click → Open
    codesign --force --deep --sign - "$APP"
    DMG="$(mktemp -d)"
    cp -R "$APP" "$DMG/"
    ln -s /Applications "$DMG/Applications"
    hdiutil create -volname Synapse -srcfolder "$DMG" -ov -format UDZO "$OUT/Synapse-$VERSION-macos-$ARCH.dmg"
    ;;

  MINGW* | MSYS* | CYGWIN*)
    STAGE="$OUT/Synapse"
    mkdir -p "$STAGE"
    EXE="$(find "$BUILD" -name Synapse.exe | head -n1)"
    cp "$EXE" "$STAGE/Synapse.exe"
    cp "$ORT/onnxruntime.dll" "$STAGE/"
    resources "$STAGE"
    (cd "$OUT" && 7z a -tzip "Synapse-$VERSION-windows-x64.zip" Synapse >/dev/null)
    ;;
  *)
    echo "unsupported platform" >&2
    exit 1
    ;;
esac
ls -la "$OUT"
