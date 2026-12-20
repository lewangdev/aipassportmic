// main/hid_ble.h —— 标准 BLE HID(HID over GATT):键盘 + 媒体键 + 鼠标,外加设备信息与电量服务。
//
// Mac 在"系统设置 → 蓝牙"里连接一次(Just Works 配对、绑定)之后,本机就是一个普通的蓝牙键鼠,
// 不需要 App。报告特征要求加密读,Mac 首次读取时会自动发起配对。
// 与 D3200 麦克风服务共用同一条 BLE 连接(macOS 会复用到同一个外设上)。
//
// 报告(Report ID):
//   1 键盘  [修饰键][保留][键 × 6]
//   2 媒体  [用法 16 位小端]
//   3 鼠标  [按键][X 16 位][Y 16 位][滚轮][横向滚动]
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "host/ble_gatt.h"

// 注册到 GATT 的服务表(sc_ble 一起 count_cfg / add_svcs)。
extern const struct ble_gatt_svc_def HID_BLE_SVCS[];

// 以下由 sc_ble 的 GAP 回调调用(NimBLE host 任务)。
void hid_ble_on_connect(uint16_t conn);
void hid_ble_on_disconnect(void);
void hid_ble_on_encrypted(bool encrypted);
// 返回 true 表示这是 HID / 电量的 CCCD。
bool hid_ble_on_subscribe(uint16_t attr_handle, bool notify);

// 已加密且主机订阅了对应报告。
bool hid_ble_keyboard_ready(void);
bool hid_ble_mouse_ready(void);
bool hid_ble_encrypted(void);
// Mac 是否以 HID 主机身份连着(任一报告已订阅)。
bool hid_ble_host_attached(void);

esp_err_t hid_ble_keyboard(uint8_t mods, const uint8_t keys[6]);
esp_err_t hid_ble_consumer(uint16_t usage);
esp_err_t hid_ble_mouse(uint8_t buttons, int16_t dx, int16_t dy, int8_t wheel, int8_t pan);
// 更新电量(0~100);变化且已订阅时通知。
void hid_ble_set_battery(uint8_t percent);
