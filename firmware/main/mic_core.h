// main/mic_core.h —— AI Passport 无线麦克风核心:D3200 协议命令分发、收音状态机、实时推流。
//
// 对 Mac 端 App 而言,本机就是一颗 soundcore Work(D3200):
//   - 按 OK 开麦 → 推送 18 82 01 与 1A 06 <fileId>,Mac 端 App 随即用 1A 07 拉实时流;
//   - 再按 OK 关麦 → 推送 18 82 00(附时长),Mac 端 App 收尾并删掉这条临时录音;
//   - Mac 端 App 也可以主动发 18 82 01/02/00 开始/暂停/结束(键盘 fn 拉起)。
// 音频只在 RAM 里保留最近几秒(见 mic_store.h),不写闪存。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bsp_button.h"
#include "esp_err.h"

#define MIC_FIRMWARE_VERSION "01.00"
#define MIC_APP_VERSION      "1.1.0"

typedef enum {
    MIC_LINK_OFF = 0,           // BLE 未运行
    MIC_LINK_ADVERTISING,       // 广播中,等待 Mac 连接
    MIC_LINK_CONNECTING,        // 已连接,尚未订阅通知
    MIC_LINK_CONNECTED,         // 已连接并订阅通知
} mic_link_t;

typedef enum {
    MIC_STATE_OFF = 0,          // 麦克风关闭
    MIC_STATE_LIVE,             // 正在收音
    MIC_STATE_PAUSED,           // 被 Mac 暂停(Mac 端 App 结束流程中的短暂状态)
} mic_state_t;

typedef struct {
    mic_link_t link;
    bool session;               // ECDH 会话已建立(音频加密传输)
    bool bound;
    bool bind_pending;          // 等用户按 OK 确认配对
    mic_state_t state;
    uint32_t live_seconds;      // 本次收音时长
    uint8_t level;              // 麦克风电平 0..100
    bool streaming;             // 实时流正在推给 Mac
    uint32_t stream_frames;     // 本次已推送帧数
    uint32_t total_live_s;      // 开机以来累计收音秒数
    uint16_t mtu;
    uint16_t conn_itvl_x125;    // 连接间隔(1.25 ms 单位)
    int8_t rssi;
    int battery_soc;            // -1 = 不可用
    int battery_mv;             // -1 = 不可用
    uint8_t mac[6];
    char toast[48];             // 最近一条提示(空 = 无)
    // 省电策略输入(毫秒,esp_timer 时基)
    int64_t last_active_ms;
    int64_t last_wake_ms;
    int64_t link_change_ms;
} mic_snapshot_t;

esp_err_t mic_core_start(void);
// 输入任务调用(非按键回调上下文)。只处理 OK 键。
void mic_core_key(bsp_btn_t btn, bsp_btn_ev_t ev);
// 用户有操作(任意键):刷新"活跃"与"亮屏"时间。
void mic_core_note_user(void);
// 键鼠模式在用:只刷新"活跃"时间(推迟空闲休眠),不点亮屏幕。
void mic_core_note_activity(void);
// 开 / 关麦(键盘模式里映射到"开关麦"的手势)。
void mic_core_toggle_mic(void);
// 输入模式 / 设置变化:提示、推送状态给 App、必要时请求配对。只入队,任意任务可调用。
void mic_core_input_changed(bool mode_changed);
bool mic_core_bind_pending(void);
void mic_core_snapshot(mic_snapshot_t *out);
// 深睡前调用:结束收音、通知 Mac、断开 BLE。阻塞至多约 1 s。
void mic_core_prepare_sleep(void);
