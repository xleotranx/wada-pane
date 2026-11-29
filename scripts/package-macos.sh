#!/usr/bin/env bash
set -euo pipefail

# Build and package Wada Snap.app (macOS arm64 Release, unsigned by default).
# Optional future signing/notarization hooks:
#   SIGN_IDENTITY="Developer ID Application: ..." ./scripts/package-macos.sh
#   NOTARY_PROFILE="wada-notary" SIGN_IDENTITY="..." ./scripts/package-macos.sh

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT_DIR/build/snap-release}"
DIST_DIR="${DIST_DIR:-$ROOT_DIR/dist}"
ARCH="${ARCH:-arm64}"
DEPLOY_TARGET="${DEPLOY_TARGET:-14.0}"

VERSION="$(sed -n 's/^project(wada_pane VERSION \([0-9][0-9.]*\).*/\1/p' "$ROOT_DIR/CMakeLists.txt" | head -n 1)"
VERSION="${VERSION:-0.3.0}"

echo "==> Configuring Release build (Wada Snap ${VERSION}, ${ARCH}, macOS ${DEPLOY_TARGET}+)"
cmake -S "$ROOT_DIR" -B "$BUILD_DIR" \
  -DWADA_BUILD_SNAP=ON \
  -DWADA_PANE_TESTS=ON \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOY_TARGET"

echo "==> Building Wada Snap and test suites"
cmake --build "$BUILD_DIR" --parallel

echo "==> Running automated test suites"
ctest --test-dir "$BUILD_DIR" --output-on-failure

APP_PATH="$BUILD_DIR/Wada Snap.app"
BIN_PATH="$APP_PATH/Contents/MacOS/Wada Snap"

echo "==> Running --doctor self-check"
"$BIN_PATH" --doctor

if [[ -n "${SIGN_IDENTITY:-}" ]]; then
  echo "==> Signing app bundle with identity: $SIGN_IDENTITY"
  codesign --force --deep --options runtime --timestamp \
    --sign "$SIGN_IDENTITY" "$APP_PATH"
  codesign --verify --deep --strict --verbose=2 "$APP_PATH"
else
  echo "==> Skipping Developer ID signing (unsigned local/direct build)"
fi

mkdir -p "$DIST_DIR"
ZIP_PATH="$DIST_DIR/Wada-Snap-${VERSION}-${ARCH}.zip"
DMG_PATH="$DIST_DIR/Wada-Snap-${VERSION}-${ARCH}.dmg"

echo "==> Creating ZIP archive: $ZIP_PATH"
rm -f "$ZIP_PATH"
ditto -c -k --sequesterRsrc --keepParent "$APP_PATH" "$ZIP_PATH"

echo "==> Creating DMG image: $DMG_PATH"
STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "$STAGE_DIR"' EXIT
cp -R "$APP_PATH" "$STAGE_DIR/"
ln -s /Applications "$STAGE_DIR/Applications"
rm -f "$DMG_PATH"
hdiutil create -volname "Wada Snap ${VERSION}" \
  -srcfolder "$STAGE_DIR" \
  -ov -format UDZO \
  "$DMG_PATH" >/dev/null

if [[ -n "${SIGN_IDENTITY:-}" && -n "${NOTARY_PROFILE:-}" ]]; then
  echo "==> Submitting DMG for notarization (profile: $NOTARY_PROFILE)"
  xcrun notarytool submit "$DMG_PATH" --keychain-profile "$NOTARY_PROFILE" --wait
  xcrun stapler staple "$DMG_PATH"
fi

echo "==> Packaging complete:"
ls -lh "$ZIP_PATH" "$DMG_PATH"
