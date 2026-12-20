#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUNDLE_ID="${BEANMIC_BUNDLE_ID:-io.github.forrestchang.BeanMic}"
INSTALL_DIR="${BEANMIC_INSTALL_DIR:-$HOME/Applications}"
APP="$INSTALL_DIR/BeanMic.app"

echo "==> Building BeanMic (release)..."
cd "$ROOT"
swift build -c release

# 自带虚拟麦克风驱动（基于 BlackHole 编译），App 首次启动时引导安装，用户无需单独装 BlackHole。
if [ "${BEANMIC_SKIP_DRIVER:-0}" != "1" ]; then
  "$ROOT/scripts/build-driver.sh"
fi

echo "==> Packaging $APP..."
pkill -x BeanMic 2>/dev/null || true
sleep 0.3

rm -rf "$APP/Contents/Resources/BeanMicAudio.driver"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$ROOT/.build/release/BeanMic" "$APP/Contents/MacOS/BeanMic"
if [ -d "$ROOT/.build/driver/BeanMicAudio.driver" ]; then
  cp -R "$ROOT/.build/driver/BeanMicAudio.driver" "$APP/Contents/Resources/"
fi

cat > "$APP/Contents/Info.plist" << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>BeanMic</string>
    <key>CFBundleExecutable</key>
    <string>BeanMic</string>
    <key>CFBundleIdentifier</key>
    <string>${BUNDLE_ID}</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>BeanMic</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0.0</string>
    <key>CFBundleVersion</key>
    <string>1</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.0</string>
    <key>LSUIElement</key>
    <true/>
    <key>NSBluetoothAlwaysUsageDescription</key>
    <string>BeanMic needs Bluetooth access to connect to your soundcore Work (D3200) recorder and stream live audio.</string>
    <key>NSBluetoothPeripheralUsageDescription</key>
    <string>BeanMic needs Bluetooth access to connect to your soundcore Work (D3200) recorder and stream live audio.</string>
</dict>
</plist>
EOF

# Prefer a local Apple Development signing identity if present (preserves TCC permissions across rebuilds);
# otherwise fall back to ad-hoc signing.
SIGN_ID="${BEANMIC_SIGN_IDENTITY:-}"
if [ -z "$SIGN_ID" ]; then
  SIGN_ID="$(security find-identity -v -p codesigning 2>/dev/null | awk -F'"' '/Apple Development:/{print $2; exit}' || true)"
fi

[ -n "$SIGN_ID" ] || SIGN_ID="-"
if [ "$SIGN_ID" = "-" ]; then
  echo "==> Signing ad-hoc (no local Apple Development certificate found)"
else
  echo "==> Signing with: $SIGN_ID"
fi
# 先签内嵌驱动（coreaudiod 加载时校验它自己的签名），再签外层 App。
DRIVER="$APP/Contents/Resources/BeanMicAudio.driver"
if [ -d "$DRIVER" ]; then
  codesign --force --sign "$SIGN_ID" --timestamp=none "$DRIVER"
fi
codesign --force --sign "$SIGN_ID" --identifier "$BUNDLE_ID" "$APP"

echo "==> Done! Launch with:"
echo "    open \"$APP\""
