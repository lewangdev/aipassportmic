#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APP_NAME="AI Passport Mic"
EXECUTABLE="AIPassportMic"
VERSION="${AIPM_VERSION:-1.2.0}"
BUNDLE_ID="${AIPM_BUNDLE_ID:-io.github.lewangdev.AIPassportMic}"
INSTALL_DIR="${AIPM_INSTALL_DIR:-$HOME/Applications}"
APP="$INSTALL_DIR/$APP_NAME.app"

echo "==> Building $APP_NAME (release)..."
cd "$ROOT"
# AIPM_UNIVERSAL=1 同时编译 Apple Silicon 与 Intel（发布用）；默认只编译本机架构。
BUILD_ARGS=(-c release)
if [ "${AIPM_UNIVERSAL:-0}" = "1" ]; then BUILD_ARGS+=(--arch arm64 --arch x86_64); fi
swift build "${BUILD_ARGS[@]}"
BIN_DIR="$(swift build "${BUILD_ARGS[@]}" --show-bin-path)"

# 自带虚拟麦克风驱动（基于 BlackHole 编译），App 首次启动时引导安装，用户无需单独装 BlackHole。
if [ "${AIPM_SKIP_DRIVER:-0}" != "1" ]; then
  "$ROOT/scripts/build-driver.sh"
fi

echo "==> Packaging $APP..."
# 打包到自定义目录（如制作发布包）时不打断正在运行的 App。
if [ -z "${AIPM_INSTALL_DIR:-}" ]; then
  pkill -x "$EXECUTABLE" 2>/dev/null || true
  pkill -x BeanMic 2>/dev/null || true     # 改名前的旧版本
  sleep 0.3
fi

rm -rf "$APP/Contents/Resources/AIPassportMicAudio.driver"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN_DIR/$EXECUTABLE" "$APP/Contents/MacOS/$EXECUTABLE"
if [ -d "$ROOT/.build/driver/AIPassportMicAudio.driver" ]; then
  cp -R "$ROOT/.build/driver/AIPassportMicAudio.driver" "$APP/Contents/Resources/"
fi

cat > "$APP/Contents/Info.plist" << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>${APP_NAME}</string>
    <key>CFBundleExecutable</key>
    <string>${EXECUTABLE}</string>
    <key>CFBundleIdentifier</key>
    <string>${BUNDLE_ID}</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>${APP_NAME}</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>${VERSION}</string>
    <key>CFBundleVersion</key>
    <string>${VERSION}</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.0</string>
    <key>LSUIElement</key>
    <true/>
    <key>NSBluetoothAlwaysUsageDescription</key>
    <string>AI Passport Mic needs Bluetooth access to connect to your AI Passport or soundcore Work (D3200) recorder and stream live audio.</string>
    <key>NSBluetoothPeripheralUsageDescription</key>
    <string>AI Passport Mic needs Bluetooth access to connect to your AI Passport or soundcore Work (D3200) recorder and stream live audio.</string>
</dict>
</plist>
EOF

# Prefer a local Apple Development signing identity if present (preserves TCC permissions across rebuilds);
# otherwise fall back to ad-hoc signing.
SIGN_ID="${AIPM_SIGN_IDENTITY:-}"
if [ -z "$SIGN_ID" ]; then
  SIGN_ID="$(security find-identity -v -p codesigning 2>/dev/null | awk -F'"' '/Apple Development:/{print $2; exit}' || true)"
fi

[ -n "$SIGN_ID" ] || SIGN_ID="-"
if [ "$SIGN_ID" = "-" ]; then
  echo "==> Signing ad-hoc"
else
  echo "==> Signing with: $SIGN_ID"
fi
# 先签内嵌驱动（coreaudiod 加载时校验它自己的签名），再签外层 App。
DRIVER="$APP/Contents/Resources/AIPassportMicAudio.driver"
if [ -d "$DRIVER" ]; then
  codesign --force --sign "$SIGN_ID" --timestamp=none "$DRIVER"
fi
codesign --force --sign "$SIGN_ID" --identifier "$BUNDLE_ID" "$APP"

echo "==> Done! Launch with:"
echo "    open \"$APP\""
