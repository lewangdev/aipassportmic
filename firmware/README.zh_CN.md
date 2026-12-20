<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# AI Passport Mic 固件

本固件把 FoloToy AI Passport 变成 Mac 的**无线麦克风**。Mac 端用
[AI Passport Mic App](https://github.com/lewangdev/aipassportmic):它通过 BLE 接收实时 Opus 音频,
解码后送进 App 自带的虚拟麦克风 `AI Passport Mic`,任何语音输入法或会议软件选
`AI Passport Mic` 就能收音,MacBook 合盖也能用。不需要另外安装 BlackHole。

Mac 端 App 源自 BeanMic,原本只支持安克 AI 录音豆(soundcore Work / D3200)。本固件让
AI Passport 以 D3200 的身份广播,沿用同样的 BLE 协议和加密,所以 App 不需要为它做特殊适配。

## 使用

1. 烧录固件(见下方「烧录」);在 Mac 上安装并启动 AI Passport Mic App,首次启动按提示输入一次管理员
   密码安装虚拟麦克风,再在系统设置或输入法里把麦克风选为 `AI Passport Mic`。
2. App 会自动扫描并连接名为 **AI Passport Mic** 的设备。屏幕左上角变成蓝色“已连接”。
3. 按 **OK** 开麦:圆盘变红,外圈随音量跳动,显示计时和“已推送到 Mac”。App 把声音
   送进 `AI Passport Mic`;如果在 App 里选了按钮快捷键,它还会同时触发语音输入法。
4. 再按 **OK** 关麦。App 会删除这段临时录音。

也可以在 App 菜单栏或用键盘 `fn` 从 Mac 端开麦、关麦,设备屏幕会同步显示。

| 按键 | 动作 |
| --- | --- |
| OK 单击 | 开麦 / 关麦(息屏时也直接生效);有配对请求时确认配对 |
| ▼ / ▲ 单击 | 麦克风页 → 设备状态 → 省电设置 |
| 设置页 ▲ / ▼ / OK | 选择 / 修改;OK 长按返回麦克风页 |

息屏或暗屏时按 ▲/▼ 只点亮屏幕,不会翻页。

## 键盘与空中鼠标模式

长按 **▲** 依次切换:麦克风 → 键盘 → 空中鼠标 → 麦克风。空中鼠标只在 Motion 版上出现
(开机时自动检测陀螺仪)。当前模式保存在 NVS。

两种模式都是标准蓝牙 HID。先在 macOS“系统设置 → 蓝牙”里连接一次 **AI Passport Mic**,
或在 App 菜单里选“配对为蓝牙键鼠…”。配对后不开 App 也能用;只有麦克风和修改设置需要 App。

键盘模式的默认按键(可在 App 菜单“AI Passport 键鼠”里修改):

| 按键 | 单击 | 双击 | 长按 |
| --- | --- | --- | --- |
| ▲ | 上 | – | 切换模式(固定) |
| ▼ | 下 | – | 退格(按住连删) |
| OK | 回车 | Esc | 开麦 / 关麦 |

只设置了单击的键按下即发送,没有手势判定延迟。三个键共用一个 ADC 引脚,不能同时按。

空中鼠标:转动设备移动光标。

| 按键 | 作用 |
| --- | --- |
| OK | 左键(按住可拖拽) |
| ▲ 单击 / 长按 | 右键 / 切换模式 |
| ▼ 按住 | 点头或左右转动来滚动 |
| ▼ 单击 | 暂停 / 恢复光标 |

光标由转动的角速度控制,不是倾斜角度,并做了重力补偿,斜着拿方向也正确。陀螺仪零偏在
静止时自动校准,首次进入时请放稳 1 秒。按键瞬间光标会短暂冻结,避免点歪。算法见
`main/air_mouse.c`。

## 界面

深色界面,一屏只讲一件事。所有页面顶栏左侧是蓝牙状态,右侧是电量(USB 供电时显示闪电)。

- **麦克风页**:中央大圆盘就是麦克风。关麦时为灰色,收音时变红并显示计时,外圈像音量表
  一样随声音跳动;暂停时为琥珀色。下方显示是否已推送到 Mac;底部是按键提示,临时提示
  (“已连接”“Mac 已开麦”“无人接收，已自动关麦”等)以琥珀色显示在同一行。
- **设备状态**:连接、是否加密与 MTU、信号强度与连接间隔、电量与电压、供电方式、
  开机以来累计收音时长、MAC、固件版本。
- **省电设置**:亮屏时长、未连接时休眠、连接空闲休眠、立即休眠;底部显示还有多久会
  自动休眠。设置保存在 NVS,重启后保留。
- **配对请求**:手机 App 发起配对时弹出提示,按 OK 确认。
- **休眠提示**:深睡前显示 2 秒原因;这期间按任意键取消(电量耗尽时除外)。

非麦克风页 20 秒无操作自动回到麦克风页。

## 续航与低功耗

| 状态 | 做了什么 |
| --- | --- |
| 亮屏 | 有操作或状态变化后亮屏(默认 15 秒),再暗屏 10 秒 |
| 息屏待机 | 关背光;面板进入 Sleep In;暂停 LVGL;按键从 5 ms 轮询改成 100 ms 巡检;不收音时没有 PM 锁,CPU 动态降频并自动浅睡眠;BLE 打开 modem sleep,空闲时请求 90–120 ms 连接间隔,断开 60 秒后广播间隔放宽到 500–700 ms |
| 收音 | 只在收音时打开 ES8311 和 Opus 编码,并锁定最高 CPU 频率;连接间隔请求 15–30 ms;音频只在 RAM 里保留最近几秒,不写闪存 |
| 深睡 | 未连接 5 分钟,或已连接但 30 分钟没有收音和操作(可设置 15/30/60 分钟或从不),或电量 ≤2% 时进入 deep sleep;按任意键唤醒(唤醒那一下不会开麦) |

不会自动深睡的情况:正在收音、等待配对确认、接在电脑 USB 上(由 USB 供电,串口可用)。
开着麦却没有 Mac 在接收(没连接,或连上了但没拉流)时,60 秒后自动关麦,避免空耗电。

连接参数和广播间隔只是向 Mac 请求,最终由 macOS 决定。深睡唤醒后设备会重新广播,
App 自动重连(它的重试间隔最长 15 秒)。

## 与 Mac 端 App 的协议约定

- 按 OK 开麦:推送 `18 82 01` 和 `1A 06 <fileId>`,App 随即用 `1A 07` 拉实时流。
- 按 OK 关麦:直接结束本条录音,推送 `18 82 00`(带时长),推流任务发完剩余帧后发 `1A 0A`。
  App 读设备信息(此时不在录音)后用 `1A 10` 删除这条临时录音。
- Mac 端发 `18 82 01 / 02 / 00` 分别开始 / 暂停 / 结束。
- 实时流请求的起点如果比最新音频落后 1.5 秒以上(断线重连后“接管”正在进行的收音),
  只从最新 200 ms 开始推,不会把旧音频灌给 Mac。
- 音频为 16 kHz 单声道 Opus(SILK 宽带,20 ms/帧,16 kbps),与参考固件相同;有 ECDH
  会话时逐帧 AES-CTR 加密。
- 不支持:OTA、Wi‑Fi 批量导出(`1A 05` 返回失败,因为音频不落盘)、离线下载已结束录音的音频。

## 实现结构

| 文件 | 作用 |
| --- | --- |
| `main/main.c` | 启动、按键分发、亮屏/暗屏/息屏状态机、PM 锁、深睡流程、省电设置持久化 |
| `main/mic_core.*` | D3200 命令分发、收音状态机、实时推流任务、连接参数切换、无人接收自动关麦 |
| `main/mic_store.*` | 纯内存录音表与实时起点策略(纯 C,host 测试) |
| `main/mic_policy.*` | 亮屏/息屏/深睡策略与设置选项(纯 C,host 测试) |
| `main/mic_ui.*` | LVGL 界面 |
| `main/sc_*` | 沿用参考固件的 D3200 协议、加密、BLE 外设、Opus 采集编码 |
| `components/bsp` | 新增 `bsp_button_set_idle_poll()`(息屏慢速按键巡检)与 `bsp_display_set_sleep()`(可恢复的面板休眠) |
| `assets/fonts/mic_font_*.c` | 阿里巴巴普惠体 3.0 的界面字库子集,由 `tools/gen_mic_fonts.py` 生成 |

## 烧录

到 [GitHub Releases](https://github.com/lewangdev/aipassportmic/releases) 下载
`AI-Passport-Mic-firmware-<版本>.bin`。这是完整的合并镜像,**从 `0x0` 写入**,会覆盖设备上原有的
固件和设置。用 USB 数据线把 AI Passport 接到电脑,然后:

```bash
pip install esptool
python -m esptool --chip esp32c3 write_flash 0x0 AI-Passport-Mic-firmware-<版本>.bin
```

多台串口设备时用 `-p <端口>` 指定(macOS 上一般是 `/dev/cu.usbmodem*`)。不想装命令行工具,也可以
用浏览器打开 [ESP Web Flasher](https://espressif.github.io/esptool-js/),连接设备后把同一个文件
写到地址 `0x0`。

## 从源码构建

固件源码在本仓库的 `firmware/` 目录,需要 ESP-IDF 5.5.3:

```bash
cd firmware
. ~/esp/esp-idf-v5.5.3/export.sh
./tools/validate.sh            # 静态检查 + host 测试 + 固件构建 + 合并镜像校验
```

合并镜像位于 `firmware/build/AI-Passport-Mic-full.bin`,同样从 `0x0` 烧录。

界面默认中文。英文版用同一份源码加一个只替换界面文案的补丁(在仓库根目录执行,再按上面步骤构建):

```bash
git apply firmware/patches/english-ui.patch
```

## 验证情况

- Host 测试:`mic_store`、`mic_policy`、BSP 按键慢速巡检、`sc_proto`、`sc_ring`;
  `tests/test_sc_client_compat.py` 在安装了 Python `cryptography` 的环境里把设备端加密与
  客户端逻辑互相校验。
- 固件可构建,合并镜像通过 `tools/verify_firmware.py`。
- 真机已验证:烧录与启动正常(屏幕、电量计、ES8311、Opus 编码器、BLE 均初始化成功);
  App 能扫描、连接并完成 ECDH 加密握手,读到固件版本与电量。
- **尚未在真机验证**:App 实际收音与音质、按键/屏幕交互、息屏与浅睡眠下 BLE 连接的
  稳定性、各状态实测电流、深睡唤醒与重连时间。

请仅在自己拥有的硬件上、出于互通目的使用。soundcore 与 Anker 是其各自所有者的商标;
本项目与它们无关。
