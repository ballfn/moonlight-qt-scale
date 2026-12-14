#!/usr/bin/env bash
set -euo pipefail

BUILD_CONFIG="Release"
BUILD_ROOT="$PWD/build"
SOURCE_ROOT="$PWD"
BUILD_FOLDER="$BUILD_ROOT/build-macos"
DEPLOY_FOLDER="$BUILD_ROOT/deploy-macos"

echo "=== Downloading Moonlight macOS dependencies ==="
python3 "$SOURCE_ROOT/setup-deps.py"

rm -rf "$BUILD_FOLDER" "$DEPLOY_FOLDER"
mkdir -p "$BUILD_FOLDER" "$DEPLOY_FOLDER"

export CFLAGS="-flto=thin"
export CXXFLAGS="-flto=thin"
export LDFLAGS="-flto=thin"

echo "=== Configuring Moonlight-Qt (macOS Universal) ==="
pushd "$BUILD_FOLDER"
qmake "$SOURCE_ROOT/moonlight-qt.pro" QMAKE_APPLE_DEVICE_ARCHS="x86_64 arm64"
echo "=== Compiling Moonlight-Qt ==="
make -j"$(sysctl -n hw.logicalcpu)" release
popd

echo "=== Running macdeployqt ==="
macdeployqt "$BUILD_FOLDER/app/Moonlight.app" -qmldir="$SOURCE_ROOT/app/gui" -appstore-compliant
find "$BUILD_FOLDER/app/Moonlight.app/" -name '*.dSYM' -exec rm -rf {} +

echo "=== Building Tailscale Go plugin (universal libmoonlight_tailscale.dylib) ==="
pushd "$SOURCE_ROOT/tailscale-plugin"
go mod tidy
CGO_ENABLED=1 GOOS=darwin GOARCH=arm64 CGO_CFLAGS="-arch arm64 -mmacosx-version-min=11.0" CGO_LDFLAGS="-arch arm64 -mmacosx-version-min=11.0" \
  go build -buildmode=c-shared -ldflags="-s -w" -o "$BUILD_FOLDER/libmoonlight_tailscale_arm64.dylib" .
CGO_ENABLED=1 GOOS=darwin GOARCH=amd64 CGO_CFLAGS="-arch x86_64 -mmacosx-version-min=11.0" CGO_LDFLAGS="-arch x86_64 -mmacosx-version-min=11.0" \
  go build -buildmode=c-shared -ldflags="-s -w" -o "$BUILD_FOLDER/libmoonlight_tailscale_amd64.dylib" .
lipo -create \
  "$BUILD_FOLDER/libmoonlight_tailscale_arm64.dylib" \
  "$BUILD_FOLDER/libmoonlight_tailscale_amd64.dylib" \
  -output "$BUILD_FOLDER/app/Moonlight.app/Contents/MacOS/libmoonlight_tailscale.dylib"
popd

echo "=== Ad-hoc signing Moonlight.app ==="
codesign --force --deep --sign - "$BUILD_FOLDER/app/Moonlight.app"

echo "=== Staging Portable Folder & Packaging Zip ==="
cp -R "$BUILD_FOLDER/app/Moonlight.app" "$DEPLOY_FOLDER/Moonlight.app"
touch "$DEPLOY_FOLDER/portable.dat"

OUT_ZIP="$BUILD_ROOT/Moonlight-Tailscale-macOS.zip"
rm -f "$OUT_ZIP"
ditto -c -k --sequesterRsrc "$DEPLOY_FOLDER" "$OUT_ZIP"

echo "Done: $OUT_ZIP"
