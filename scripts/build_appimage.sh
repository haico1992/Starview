#!/bin/sh
# build_appimage.sh — package the release build as a portable AppImage.
#
# Usage: scripts/build_appimage.sh [--no-fetch-tool]
#
# Requires: the release build in out/build/linux-release (cmake --build ...),
# optionally a staged /usr tree at $STAGE (default: built into /tmp/svstage
# from out/build/install-release). appimagetool is downloaded to /tmp on first
# run unless --no-fetch-tool is given.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-$ROOT/out/build/install-release}"
STAGE="${STAGE:-/tmp/svstage-appimage}"
OUTDIR="${OUTDIR:-$ROOT/dist-appimage}"
VERSION="$(sed -n 's/^project(Starview VERSION \([^ ]*\).*/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
[ -n "$VERSION" ] || VERSION=1.0.0

mkdir -p "$OUTDIR"

# 1. build + stage
if [ ! -x "$BUILD/starview" ]; then
    echo "build tree not found: $BUILD" >&2
    exit 1
fi
rm -rf "$STAGE"
DESTDIR="$STAGE" cmake --install "$BUILD" >/dev/null

# 2. assemble AppDir
APPDIR="$(mktemp -d /tmp/starview-AppDir.XXXXXX)"
trap 'rm -rf "$APPDIR"' EXIT
mkdir -p "$APPDIR/usr/bin/shaders" "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/icons/hicolor/256x256/apps"
cp "$STAGE/usr/bin/starview" "$APPDIR/usr/bin/"
# shaders/ next to the executable: the portable lookup in gpu_presenter.cpp
cp "$STAGE/usr/share/starview/shaders/"*.spv "$APPDIR/usr/bin/shaders/"
cp "$STAGE/usr/share/applications/starview.desktop" "$APPDIR/"
cp "$STAGE/usr/share/applications/starview.desktop" "$APPDIR/usr/share/applications/"
cp "$STAGE/usr/share/icons/hicolor/256x256/apps/starview.png" "$APPDIR/"
cp "$STAGE/usr/share/icons/hicolor/256x256/apps/starview.png" \
   "$APPDIR/usr/share/icons/hicolor/256x256/apps/"
cp "$STAGE/usr/share/licenses/starview/LICENSE" "$APPDIR/"
cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
export APPDIR="$(cd "$(dirname "$0")" && pwd)"
exec "$APPDIR/usr/bin/starview" "$@"
EOF
chmod +x "$APPDIR/AppRun"
chmod -R a+rX "$APPDIR"

# 3. appimagetool (fetched once into /tmp)
TOOL="${APPIMAGETOOL:-/tmp/appimagetool.AppImage}"
if [ ! -x "$TOOL" ]; then
    echo "downloading appimagetool ..."
    curl -fsSL -o "$TOOL" \
        "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"
    chmod +x "$TOOL"
fi

# 4. pack
OUT="$OUTDIR/Starview-$VERSION-x86_64.AppImage"
ARCH=x86_64 "$TOOL" --appimage-extract-and-run "$APPDIR" "$OUT"
echo "built: $OUT ($(du -h "$OUT" | cut -f1))"
