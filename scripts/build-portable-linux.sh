#!/usr/bin/env bash
set -euo pipefail

SOURCE_ROOT="$PWD"
DEPLOY_DIR="$SOURCE_ROOT/build/deploy-release"

echo "=== Building Moonlight-Qt AppDir ==="
bash "$SOURCE_ROOT/scripts/build-appimage.sh"

echo "=== Building Tailscale Go plugin (libmoonlight_tailscale.so) ==="
mkdir -p "$DEPLOY_DIR/usr/lib"
pushd "$SOURCE_ROOT/tailscale-plugin"
CGO_ENABLED=1 go mod tidy
CGO_ENABLED=1 go build -buildmode=c-shared -ldflags="-s -w" -o "$DEPLOY_DIR/usr/lib/libmoonlight_tailscale.so" .
rm -f "$DEPLOY_DIR/usr/lib/libmoonlight_tailscale.h"
popd

echo "=== Enabling Portable Mode ==="
touch "$DEPLOY_DIR/portable.dat"

cat > "$DEPLOY_DIR/Moonlight.sh" <<'EOF'
#!/usr/bin/env bash
set -e
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export APPDIR="$DIR"
export LD_LIBRARY_PATH="$DIR/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$DIR/usr/plugins"
export QML2_IMPORT_PATH="$DIR/usr/qml"
exec "$DIR/AppRun" "$@"
EOF
chmod +x "$DEPLOY_DIR/Moonlight.sh"

echo "=== Packaging Portable Zip ==="
OUT_ZIP="$SOURCE_ROOT/build/Moonlight-Tailscale-Linux-x86_64.zip"
rm -f "$OUT_ZIP"
pushd "$DEPLOY_DIR"
zip -r -y "$OUT_ZIP" .
popd

echo "Done: $OUT_ZIP"
