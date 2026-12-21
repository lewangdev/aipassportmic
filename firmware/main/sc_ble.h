// main/sc_ble.h —— D3200 BLE 外设:广播、GATT(WRITE 0x7777 / NOTIFY 0x8888)、通知发送。
// 另提供省电用的连接参数 / 广播间隔切换(见 sc_ble_set_link_mode / sc_ble_set_adv_slow)。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    void (*on_connect)(void);
    void (*on_disconnect)(void);
    void (*on_subscribe)(bool enabled);
    // NimBLE host 任务中调用:只拷贝/入队,不要做重活。
    void (*on_rx)(const uint8_t *data, size_t len);
    // 加密状态或 HID 订阅变化(NimBLE host 任务)。
    void (*on_hid_change)(void);
} sc_ble_cbs_t;

// 广播里需要的设备身份。
typedef struct {
    bool bound;                 // 厂商数据 flags bit7
} sc_ble_adv_state_t;

esp_err_t sc_ble_start(const sc_ble_cbs_t *cbs, const sc_ble_adv_state_t *adv);
esp_err_t sc_ble_stop(void);
bool sc_ble_running(void);
bool sc_ble_connected(void);
bool sc_ble_subscribed(void);
uint16_t sc_ble_mtu(void);
// 更新广播内容(绑定位变化后调用);未连接时立即生效。
void sc_ble_set_adv_state(const sc_ble_adv_state_t *adv);
void sc_ble_disconnect(void);
// 请求主机配对 / 加密(键鼠模式需要)。已加密时直接返回 ESP_OK。
esp_err_t sc_ble_request_security(void);
// 删除本机保存的全部配对信息。
esp_err_t sc_ble_forget_bonds(void);

// 连接参数档位。FAST:15~30 ms 间隔,实时音频推流需要;IDLE:90~120 ms 间隔,待机省电,
// Mac 发来的命令最多多等约一个间隔。只是向主机"请求",最终参数由 Mac 决定。
typedef enum {
    SC_BLE_LINK_FAST = 0,
    SC_BLE_LINK_IDLE,
    SC_BLE_LINK_KEYS,           // 键盘:短间隔 + 外设延迟,按键响应快、平时可跳过连接事件
    SC_BLE_LINK_MOUSE,          // 鼠标移动中:最短间隔
} sc_ble_link_mode_t;
void sc_ble_set_link_mode(sc_ble_link_mode_t mode);
// 当前协商到的连接间隔(单位 1.25 ms);未连接返回 0。
uint16_t sc_ble_conn_interval(void);
// 未连接时的广播间隔:false = 100~150 ms(快速被发现),true = 500~700 ms(省电)。
void sc_ble_set_adv_slow(bool slow);
// 最近一次读到的连接 RSSI(dBm);未连接或读失败返回 0。
int8_t sc_ble_rssi(void);
// 本机 BLE 地址(显示顺序 AA:BB:...),start 前也可调用。
void sc_ble_mac(uint8_t mac[6]);

// 发送一条完整协议帧:按 MTU 拆成多个通知,发送期间持锁,保证帧之间不交错。
// 通知缓冲不足时退避重试:第一包在 timeout_ms 内发不出返回 ESP_ERR_TIMEOUT(什么都没发,
// 可整帧重发);已开始发送的帧会发完,除非连接断开或超过 10 s 硬上限(返回 ESP_FAIL)。
esp_err_t sc_ble_send(const uint8_t *frame, size_t len, uint32_t timeout_ms);
