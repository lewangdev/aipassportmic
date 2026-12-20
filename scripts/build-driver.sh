#!/usr/bin/env bash
# 编译 AI Passport Mic 自带的虚拟麦克风驱动（Core Audio HAL 插件）。
#
# 驱动基于 BlackHole（GPL-3.0，https://github.com/ExistentialAudio/BlackHole），只通过编译期
# 常量定制，不修改源码：
#   - 对外只有一个输入设备 "AI Passport Mic"（语音输入法 / 系统设置里选它）
#   - 另有一个隐藏的输出设备，App 把解码后的音频写进去，两者共用同一个环形缓冲区
#   - 新的插件 UUID / Bundle ID / UID，与用户自己装的 BlackHole 互不冲突
#
# 输出：.build/driver/AIPassportMicAudio.driver（未签名，由 build-app.sh 统一签名）
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BLACKHOLE_REPO="${BLACKHOLE_REPO:-https://github.com/ExistentialAudio/BlackHole.git}"
BLACKHOLE_COMMIT="fd80bb03a7e64de91f95698acff67168d28ab195"   # v0.7.1
SRC="$ROOT/.build/blackhole-src"
OUT="$ROOT/.build/driver"

DRIVER_NAME="AIPassportMicAudio"
BUNDLE_ID="io.github.lewangdev.AIPassportMic.AudioDriver"
FACTORY_UUID="15a7fede-0989-468c-8544-75e4f06ed1bf"
DEVICE_NAME="AI Passport Mic"
HIDDEN_NAME="AI Passport Mic Output"

if [ ! -d "$SRC/.git" ]; then
  echo "==> Fetching BlackHole source ($BLACKHOLE_COMMIT)..."
  rm -rf "$SRC"
  git clone --quiet "$BLACKHOLE_REPO" "$SRC"
fi
git -C "$SRC" fetch --quiet origin "$BLACKHOLE_COMMIT" 2>/dev/null || true
git -C "$SRC" checkout --quiet --force "$BLACKHOLE_COMMIT"
git -C "$SRC" clean -fdxq

# 独立的插件工厂 UUID：与 BlackHole 同时安装时 coreaudiod 才能区分两个插件。
PLIST="$ROOT/.build/$DRIVER_NAME-Info.plist"
sed "s/e395c745-4eea-4d94-bb92-46224221047c/$FACTORY_UUID/g" "$SRC/BlackHole/BlackHole.plist" > "$PLIST"

echo "==> Building $DRIVER_NAME.driver..."
rm -rf "$OUT"
DEFS='$(inherited) DEBUG=0'
DEFS+=" kDriver_Name=\\\"$DRIVER_NAME\\\""
DEFS+=" kPlugIn_BundleID=\\\"$BUNDLE_ID\\\""
DEFS+=" kPlugIn_Icon=\\\"BlackHole.icns\\\""
DEFS+=" kHas_Driver_Name_Format=false"
DEFS+=" kDevice_Name=\\\"${DEVICE_NAME// /\\ }\\\""
DEFS+=" kDevice2_Name=\\\"${HIDDEN_NAME// /\\ }\\\""
DEFS+=" kManufacturer_Name=\\\"${DEVICE_NAME// /\\ }\\\""
DEFS+=" kNumber_Of_Channels=2"
DEFS+=" kDevice_IsHidden=false kDevice_HasInput=true kDevice_HasOutput=false"
DEFS+=" kDevice2_IsHidden=true kDevice2_HasInput=false kDevice2_HasOutput=true"
DEFS+=" kCanBeDefaultDevice=true kCanBeDefaultSystemDevice=false"
DEFS+=" kSampleRates=48000"

xcodebuild -quiet \
  -project "$SRC/BlackHole.xcodeproj" \
  -target BlackHole \
  -configuration Release \
  SYMROOT="$ROOT/.build/blackhole-build" \
  CONFIGURATION_BUILD_DIR="$OUT" \
  PRODUCT_NAME="$DRIVER_NAME" \
  PRODUCT_BUNDLE_IDENTIFIER="$BUNDLE_ID" \
  INFOPLIST_FILE="$PLIST" \
  MACOSX_DEPLOYMENT_TARGET=14.0 \
  ARCHS="arm64 x86_64" ONLY_ACTIVE_ARCH=NO \
  CODE_SIGNING_ALLOWED=NO CODE_SIGN_IDENTITY="" DEVELOPMENT_TEAM="" \
  GCC_PREPROCESSOR_DEFINITIONS="$DEFS"

# 驱动源码许可证随二进制一起分发（GPL-3.0 要求）。
cp "$SRC/LICENSE" "$OUT/$DRIVER_NAME.driver/Contents/Resources/LICENSE-BlackHole.txt"
printf 'Built from %s at commit %s\nBuild script: scripts/build-driver.sh (AI Passport Mic)\n' \
  "$BLACKHOLE_REPO" "$BLACKHOLE_COMMIT" > "$OUT/$DRIVER_NAME.driver/Contents/Resources/SOURCE.txt"

echo "==> Driver: $OUT/$DRIVER_NAME.driver"
