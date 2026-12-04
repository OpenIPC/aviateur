#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/appimage-build-release}"
OUTPUT_DIR="${OUTPUT_DIR:-$ROOT_DIR/dist}"
VECGUI_VULKAN="${VECGUI_VULKAN:-OFF}"
VERSION="${VERSION:-}"
JOBS="${JOBS:-$(nproc)}"

LINUXDEPLOY_FILE="linuxdeploy-x86_64.AppImage"
LINUXDEPLOY_URL="https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/${LINUXDEPLOY_FILE}"

echo "[Aviateur] Building Linux Release in: $BUILD_DIR"
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

cmake -S "$ROOT_DIR" -B "$BUILD_DIR" \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_BUILD_TYPE=Release \
    -DVECGUI_VULKAN="$VECGUI_VULKAN"

cmake --build "$BUILD_DIR" --parallel "$JOBS"

BIN_DIR="$BUILD_DIR/bin"
if [ ! -f "$BIN_DIR/aviateur" ]; then
    echo "Error: Binary not found at $BIN_DIR/aviateur" >&2
    exit 1
fi
if [ ! -d "$BIN_DIR/assets" ]; then
    echo "Error: Assets directory not found at $BIN_DIR/assets" >&2
    exit 1
fi

if [ ! -f "$LINUXDEPLOY_FILE" ]; then
    echo "[Aviateur] Downloading $LINUXDEPLOY_FILE..."
    if command -v curl >/dev/null 2>&1; then
        curl -fSL -o "$LINUXDEPLOY_FILE" "$LINUXDEPLOY_URL"
    else
        wget -O "$LINUXDEPLOY_FILE" "$LINUXDEPLOY_URL"
    fi
fi
chmod +x "$LINUXDEPLOY_FILE"

APPDIR="$BUILD_DIR/AppDir"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/icons/hicolor/128x128/apps"

# vecgui::get_asset_dir reads $APPDIR/assets/ when running inside an AppImage.
cp -r "$BIN_DIR/assets" "$APPDIR/assets"
cp "$ROOT_DIR/assets/logo.png" "$APPDIR/usr/share/icons/hicolor/128x128/apps/aviateur.png"
cp "$BIN_DIR/aviateur" "$APPDIR/usr/bin/aviateur"

echo "[Aviateur] Packaging AppImage..."
# APPIMAGE_EXTRACT_AND_RUN=1 avoids FUSE dependency in CI/container environments.
APPIMAGE_EXTRACT_AND_RUN=1 "./$LINUXDEPLOY_FILE" \
    --appdir "$APPDIR" \
    -e "$BIN_DIR/aviateur" \
    -i "$ROOT_DIR/assets/logo.png" \
    -d "$ROOT_DIR/aviateur.desktop" \
    --output appimage

GENERATED_APPIMAGE="$(find "$BUILD_DIR" -maxdepth 1 -name '*.AppImage' ! -name "$LINUXDEPLOY_FILE" | head -n 1)"
if [ -z "$GENERATED_APPIMAGE" ] || [ ! -f "$GENERATED_APPIMAGE" ]; then
    echo "Error: Generated AppImage not found in $BUILD_DIR" >&2
    exit 1
fi

mkdir -p "$OUTPUT_DIR"
if [ -n "$VERSION" ]; then
    TARGET_NAME="Aviateur-${VERSION}-linux-x86_64.AppImage"
else
    TARGET_NAME="Aviateur-linux-x86_64.AppImage"
fi

mv -f "$GENERATED_APPIMAGE" "$OUTPUT_DIR/$TARGET_NAME"
chmod +x "$OUTPUT_DIR/$TARGET_NAME"
echo "[Aviateur] AppImage created at: $OUTPUT_DIR/$TARGET_NAME"
