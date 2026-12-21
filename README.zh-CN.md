# AI Passport Mic

**把 FoloToy AI Passport 或安克 AI 录音豆（soundcore Work / D3200，含国内飞书版）变成 Mac 实时无线麦克风——MacBook 合盖也能用。**

[English](README.md)

本仓库包含两部分：

- **AI Passport Mic App**（仓库根目录）：macOS 菜单栏 App，通过蓝牙接收设备的实时音频，送进 App 自带的虚拟麦克风「AI Passport Mic」。
- **AI Passport 麦克风固件**（[`firmware/`](firmware/)）：刷进 FoloToy AI Passport 后，它就能作为上面这个 App 的麦克风使用。

App 源自 [BeanMic](https://github.com/forrestchang/beanmic)（作者 Jiayuan Zhang），在它的基础上加入了内置虚拟麦克风驱动和 AI Passport 支持。

## 为什么需要它？

Apple Silicon 和 T2 芯片的 MacBook 合盖后会从硬件层断开内置麦克风；而 AI Passport、安克 AI 录音豆这类蓝牙设备默认不能作为 macOS 系统麦克风使用。

AI Passport Mic App 通过蓝牙 BLE 直接接管设备的实时加密音频流，本地解密解码后送入 App **自带的虚拟麦克风「AI Passport Mic」**。你电脑上原有的语音输入法（Chatterfly、Typeless、闪电说、Wispr Flow 等）直接选 `AI Passport Mic` 即可收音，不用换输入法，也**不需要另外安装 BlackHole**。

## 核心特性

- **自带虚拟麦克风**：App 内置虚拟声卡驱动，首次启动时一键授权安装；系统里只多出一个输入设备 `AI Passport Mic`，不会在扬声器列表里多出设备。
- **实时虚拟麦克风**：基于系统原生 AudioToolbox 解码，端到端延迟约 0.3～0.5 秒。
- **两种使用模式**：
  - **常驻外置麦模式（推荐）**：设备持续收音，按钮设为「仅麦克风」，语音输入仍由键盘快捷键（如 `fn`）触发——**0 冷启动延迟**，体验最顺手。
  - **按钮绑定快捷键模式（可选）**：把设备实体按钮绑定到 `fn`、`⌥ Space` 或 `⌃ Space`，按设备按钮自动唤起/结束语音输入法（也支持键盘 `fn` 反向拉起设备收音）。
- **为全天常开而优化**：
  - 纯流式处理，常开一整天内存恒定不涨。
  - 音频通过 CoreAudio HALOutput 硬绑定到虚拟声卡：切换扬声器、插拔耳机或显示器时绝不会外放到物理扬声器。
  - 蓝牙波动重连或休眠唤醒时自动续接当前录音流。
  - 自动防止输入法的自动降音（Audio Ducking）把虚拟麦克风压低或静音。
  - 停止录音后自动清理设备端产生的临时录音文件，不占存储空间。
  - 支持菜单栏一键 **开机自动启动** 与远程开关收音。
- **纯本地、无云端**：纯 Swift 实现，不经过任何云端服务器。

## 下载安装（推荐）

1. 到 [GitHub Releases](https://github.com/lewangdev/aipassportmic/releases) 下载最新的 `AI-Passport-Mic-<版本>-macOS.zip`，解压后把 `AI Passport Mic.app` 拖进「应用程序」文件夹。
2. 这个 App 没有经过 Apple 公证，第一次打开会被系统拦截。任选一种方式放行：
   - 打开 **系统设置 → 隐私与安全性**，在页面下方找到 AI Passport Mic 的提示，点「仍要打开」；或者
   - 在终端执行：`xattr -dr com.apple.quarantine "/Applications/AI Passport Mic.app"`
3. 打开 AI Passport Mic，然后按下面的「[使用步骤](#使用步骤)」操作。
4. 用 AI Passport 的话，还要给设备刷固件，见「[AI Passport 固件](#ai-passport-固件)」。

想自己从源码编译，看下面两节。

## 环境准备

- macOS 14+（推荐 Apple Silicon）
- **完整版 Xcode**（不只是 Command Line Tools）：编译内置虚拟声卡驱动需要 `xcodebuild`
- 首次编译需要联网：脚本会从 GitHub 拉取固定版本的 [BlackHole](https://github.com/ExistentialAudio/BlackHole) 源码来编译驱动

## 编译与安装

```bash
git clone https://github.com/lewangdev/aipassportmic.git
cd aipassportmic
./scripts/build-app.sh
open "$HOME/Applications/AI Passport Mic.app"
```

`build-app.sh` 会依次：编译 App → 调用 `scripts/build-driver.sh` 编译虚拟声卡驱动 → 打包到 `~/Applications/AI Passport Mic.app` → 签名（有本机 Apple Development 证书时用它，否则 ad-hoc 签名；也可以用 `AIPM_SIGN_IDENTITY=-` 强制 ad-hoc 签名）。

## 使用步骤

1. 首次启动时 App 会弹出**管理员授权**窗口，用于安装虚拟麦克风驱动（macOS 只从系统目录 `/Library/Audio/Plug-Ins/HAL` 加载声卡驱动，所以必须授权一次）。安装时系统声音会中断一两秒。
   - 如果点了取消，之后可以在菜单栏点「安装虚拟麦克风「AI Passport Mic」…」重新安装。
2. 按系统弹窗授予 **蓝牙权限**。
3. 在 **系统设置 → 声音 → 输入**（或语音输入法设置内）将麦克风设为 **`AI Passport Mic`**。
4. 在设备上开始收音（AI Passport 按 OK，录音豆按一下按钮），或在菜单栏点「开始收音」：
   - **推荐用法**：按钮绑定保持「仅麦克风」，日常直接按键盘 `fn` 触发语音输入法，秒出无冷启动延迟。
   - **按键触发用法**：在菜单栏将按钮绑定切为 `fn` / `⌥ Space` / `⌃ Space`，并按提示开启「辅助功能」权限即可。

**从 BeanMic 升级**：安装新驱动时会自动删除旧的 `BeanMicAudio.driver`；之后请在系统设置或输入法里重新选一次 `AI Passport Mic`。旧的 `BeanMic.app` 可以直接删掉。

## 虚拟麦克风驱动

| 项目 | 说明 |
|---|---|
| 驱动文件 | `/Library/Audio/Plug-Ins/HAL/AIPassportMicAudio.driver` |
| 输入设备（给输入法选） | `AI Passport Mic`，48 kHz，2 声道 |
| 输出设备 | `AI Passport Mic Output`，隐藏，只有本 App 往里写音频 |
| 更新 | App 升级后若内置驱动有变化，启动时会再次请求授权更新；菜单栏也会显示「更新虚拟麦克风驱动…」 |
| 卸载 | 菜单栏「卸载虚拟麦克风驱动…」，或手动执行下面的命令 |

```bash
sudo rm -rf /Library/Audio/Plug-Ins/HAL/AIPassportMicAudio.driver && sudo killall coreaudiod
```

- 与 BlackHole 互不冲突：驱动使用独立的插件 ID 和设备 UID，可以和你自己装的 BlackHole 同时存在。
- 兼容旧用法：没有安装内置驱动时，App 会退回使用已安装的 `BlackHole 2ch`。
- 只想编译 App、不编译驱动时：`AIPM_SKIP_DRIVER=1 ./scripts/build-app.sh`。

## AI Passport 固件

本仓库的 [`firmware/`](firmware/) 目录是 FoloToy AI Passport 的麦克风固件：它让 AI Passport 以录音豆（D3200）的身份广播，App 不需要为它做特殊适配。设备上有深色界面（麦克风 / 设备状态 / 省电设置三页），按 OK 开关麦，长时间不用会自动息屏和深睡，任意键唤醒。

长按 ▲ 可以把三个按键变成蓝牙键盘；Motion 版还能当空中鼠标。按键映射和鼠标灵敏度在 App 菜单「AI Passport 键鼠」里设置，详见[固件说明](firmware/README.zh_CN.md#键盘与空中鼠标模式)。

- **下载**：[GitHub Releases](https://github.com/lewangdev/aipassportmic/releases) 里的 `AI-Passport-Mic-firmware-<版本>.bin`。
- **烧录**：这是完整的合并镜像，从地址 `0x0` 写入（会覆盖设备原有固件和设置）：

  ```bash
  pip install esptool
  python -m esptool --chip esp32c3 write_flash 0x0 AI-Passport-Mic-firmware-<版本>.bin
  ```

  也可以用浏览器打开 [ESP Web Flasher](https://espressif.github.io/esptool-js/)，把同一个文件写到 `0x0`。
- **从源码构建**：`cd firmware && ./tools/validate.sh`（需要 ESP-IDF 5.5.3），产物是 `firmware/build/AI-Passport-Mic-full.bin`。
- **按键、界面、续航设置**：见 [firmware/README.zh_CN.md](firmware/README.zh_CN.md)。
- **配合上游 BeanMic 使用**：固件对 Mac 端来说就是一颗录音豆，而本 App 的蓝牙协议代码与上游 [BeanMic](https://github.com/forrestchang/beanmic) 完全相同，所以用上游 BeanMic 也应该能直接连接。区别是上游需要另外安装 BlackHole（`brew install blackhole-2ch && sudo killall coreaudiod`），输入法里选 `BlackHole 2ch`。推荐用本仓库的 App，不用另装驱动。两个 App 不要同时运行，否则会抢同一台设备。
- **音质**：AI Passport 推送的是 16 kHz 宽带语音（Opus SILK），足够语音输入使用，但比录音豆的全频带窄；用哪个客户端都一样。

## 已知限制

- 设备仅在收音状态下推流，未收音时虚拟麦克风输出静音。
- 录音豆的物理按键本身存在约 0.5～1 秒的硬件起录延迟，因此桌面办公场景更推荐使用「常驻外置麦 + 键盘快捷键」模式。
- 安装 / 更新 / 卸载虚拟麦克风驱动需要管理员密码，这是 macOS 的限制。
- 录音豆用户建议暂不随意升级官方新固件，避免蓝牙认证协议变更影响连接。

## 致谢

- App 源自 Jiayuan Zhang 的 [BeanMic](https://github.com/forrestchang/beanmic)（Apache-2.0）。
- 底层设备协议库基于 [imraywang/openbean](https://github.com/imraywang/openbean) 的 `OpenBeanKit`（Apache-2.0）。
- 协议逆向参考了 [tacshi/Soundcore](https://github.com/tacshi/Soundcore) 社区文档。
- 虚拟麦克风驱动由 [ExistentialAudio/BlackHole](https://github.com/ExistentialAudio/BlackHole)（GPL-3.0）编译而来，只通过编译期参数定制，未修改源码。
- AI Passport 固件基于 [FoloToy/ai-passport](https://github.com/FoloToy/ai-passport) 的 BSP（MIT）。

## 协议

App 源码采用 [Apache License 2.0](LICENSE)，详见 [NOTICE](NOTICE)。`firmware/` 目录下的 AI Passport 固件采用 [MIT License](firmware/LICENSE)（FoloToy）。

App 内打包的虚拟麦克风驱动 `AIPassportMicAudio.driver` 是基于 BlackHole 的独立程序，遵循 **GPL-3.0**；驱动包内附带了 BlackHole 的许可证（`LICENSE-BlackHole.txt`）和源码出处（`SOURCE.txt`），完整编译方法见 [`scripts/build-driver.sh`](scripts/build-driver.sh)。
