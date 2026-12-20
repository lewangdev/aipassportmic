// main/input_ctrl.h —— 三种工作模式:麦克风 / 键盘 / 空中鼠标(仅 Motion 版)。
//
// 麦克风模式下按键由界面与 mic_core 处理(与之前一致)。键盘 / 鼠标模式下三个键交给本模块,
// 通过 BLE HID 发给 Mac(需先在 Mac 的蓝牙设置里连接一次)。任何模式下长按 ▲ 切换到下一模式:
// 麦克风 → 键盘 → 鼠标(有陀螺仪时)→ 麦克风。模式、键位、鼠标灵敏度保存在 NVS。
//
// 鼠标模式按键:
//   OK      左键(按下即按下,松开即抬起,可拖拽)
//   ▲ 单击  右键        ▲ 长按  切换模式
//   ▼ 按住  滚动(上下点头 = 纵向滚动,左右转 = 横向滚动)
//   ▼ 单击  暂停 / 恢复光标(放下设备或要换个姿势时用)
//
// Mac 端 App 通过 D3200 通道上的厂商命令(类型 0x7A)读取 / 修改设置,见 INPUT_CMD_*。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "air_mouse.h"
#include "bsp_button.h"
#include "esp_err.h"
#include "keymap.h"
#include "sc_ble.h"

typedef enum {
    INPUT_MODE_MIC = 0,
    INPUT_MODE_KEYS,
    INPUT_MODE_MOUSE,
    INPUT_MODE_COUNT,
} input_mode_t;

// ---- 厂商协议(D3200 帧,type 0x7A)----
// 所有命令的回复载荷都是当前状态(INPUT_STATE_SIZE 字节):
//   [0] 协议版本  [1] 能力(bit0 HID,bit1 陀螺仪)  [2] 模式  [3] 鼠标灵敏度 1~10
//   [4] HID 状态(bit0 链路已加密 / 已配对,bit1 Mac 已作为键鼠使用)  [5..40] 键位表(见 keymap.h)
// 设备在状态变化时也会主动推送一帧 7A 01。
#define INPUT_VENDOR_TYPE     0x7A
#define INPUT_PROTO_VERSION   1
#define INPUT_CMD_GET         0x01
#define INPUT_CMD_SET_KEYMAP  0x02   // 载荷:键位表 36 字节
#define INPUT_CMD_SET_MODE    0x03   // 载荷:[模式]
#define INPUT_CMD_SET_MOUSE   0x04   // 载荷:[灵敏度]
#define INPUT_CMD_PAIR        0x05   // 请求 Mac 与本机配对(BLE 安全请求)
#define INPUT_CMD_RESET_KEYS  0x06   // 键位恢复默认
#define INPUT_CMD_UNPAIR      0x07   // 删除本机保存的全部配对
#define INPUT_CAP_HID         0x01
#define INPUT_CAP_IMU         0x02
#define INPUT_HID_ENCRYPTED   0x01
#define INPUT_HID_ATTACHED    0x02
#define INPUT_STATE_SIZE      (5 + KM_WIRE_SIZE)

typedef struct {
    input_mode_t mode;
    bool has_imu;
    bool hid_encrypted;
    bool hid_attached;
    int sensitivity;
    am_state_t mouse;
    bool scrolling;
    uint8_t buttons;
    km_map_t map;
    char flash[24];             // 最近触发的动作(短暂显示,空 = 无)
} input_snapshot_t;

// 状态变化通知(任意任务上下文调用,只入队)。mode_changed 表示模式切换了。
typedef void (*input_change_cb_t)(bool mode_changed);

// 读 NVS、探测陀螺仪、启动输入任务。在其它 I2C 用户的任务启动之前调用。
esp_err_t input_ctrl_init(input_change_cb_t on_change);
input_mode_t input_ctrl_mode(void);
bool input_ctrl_has_imu(void);
void input_ctrl_cycle_mode(void);
bool input_ctrl_set_mode(input_mode_t mode);
// 键盘 / 鼠标模式下的按键事件(PRESS / RELEASE,其余忽略)。
void input_ctrl_key(bsp_btn_t btn, bsp_btn_ev_t ev);
void input_ctrl_snapshot(input_snapshot_t *out);
// 期望的连接参数:鼠标移动中 MOUSE,键盘 / 鼠标静止 KEYS,麦克风模式 IDLE。
sc_ble_link_mode_t input_ctrl_link_pref(void);
// 处理 0x7A 命令。回复载荷写入 out(返回长度),*ok 为状态字节。
size_t input_ctrl_vendor(uint8_t id, const uint8_t *payload, size_t len, uint8_t *out, size_t cap, bool *ok);
size_t input_ctrl_state(uint8_t *out, size_t cap);
// 恢复出厂:清除保存的模式、键位与灵敏度(随后会重启)。
void input_ctrl_factory_reset(void);
// 深睡前:抬起所有键、关闭陀螺仪。
void input_ctrl_prepare_sleep(void);
const char *input_mode_name(input_mode_t mode);
