// main/mic_policy.h —— 亮屏 / 息屏 / 深睡的省电策略(纯逻辑,host 可测)。
//
// 三级省电:
//   1. 亮屏:有操作或状态变化后亮 screen_on_s 秒,再暗屏 MIC_DIM_S 秒,然后息屏
//      (关背光、面板 Sleep In、暂停 LVGL、按键改慢速巡检,CPU 可自动浅睡眠)。
//   2. 息屏待机:BLE 保持连接/广播,连接参数放宽;Mac 随时可以拉起收音。
//   3. 深睡:未连接超过 disc_sleep_min 分钟,或已连接但空闲超过 idle_sleep_min 分钟,
//      或电量耗尽,进入 deep sleep(约几十 µA),按任意键唤醒并重启。
// 收音中、USB 供电、等待绑定确认时不深睡。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MIC_DIM_S             10u   // 亮屏结束后的暗屏时长
#define MIC_LOW_BATTERY_SOC   10    // 低电量提示阈值(%)
#define MIC_CUTOFF_SOC        2     // 低于等于此值且未接 USB:保护性深睡(%)

typedef enum {
    MIC_SCREEN_ON = 0,
    MIC_SCREEN_DIM,
    MIC_SCREEN_OFF,
} mic_screen_t;

typedef enum {
    MIC_SLEEP_NONE = 0,
    MIC_SLEEP_DISCONNECTED,     // 长时间没有 Mac 连接
    MIC_SLEEP_IDLE,             // 已连接但长时间没有收音/操作
    MIC_SLEEP_LOW_BATTERY,
    MIC_SLEEP_MANUAL,           // 用户在设置页选择"立即休眠"
} mic_sleep_reason_t;

typedef struct {
    uint8_t screen_on_s;        // 亮屏时长
    uint8_t disc_sleep_min;     // 未连接多久深睡
    uint8_t idle_sleep_min;     // 已连接空闲多久深睡;0 = 从不
} mic_settings_t;

typedef struct {
    int64_t now_ms;
    int64_t last_wake_ms;       // 最近一次亮屏事件(按键、连接变化、收音开始/结束、提示)
    int64_t last_active_ms;     // 最近一次"使用"(按键、收音中、传输中、Mac 命令)
    int64_t link_change_ms;     // 最近一次连接/断开
    bool connected;             // Mac 已连接并订阅
    bool recording;             // 正在收音(含暂停)
    bool usb_powered;           // 接在电脑 USB 上
    bool hold_awake;            // 等待绑定确认等:强制亮屏、不睡
    int battery_soc;            // -1 = 不可用
} mic_power_in_t;

typedef struct {
    mic_screen_t screen;
    mic_sleep_reason_t sleep;
    // 距离自动深睡还有多少秒;-1 = 当前不会自动深睡。界面用于提示。
    int32_t sleep_in_s;
} mic_power_out_t;

void mic_settings_default(mic_settings_t *s);
// 把越界/非法值收敛到可选项上(NVS 读出的旧值等)。
void mic_settings_sanitize(mic_settings_t *s);

// 设置页的可选值循环。返回下一个值。
uint8_t mic_settings_next_screen_on(uint8_t v);
uint8_t mic_settings_next_disc_sleep(uint8_t v);
uint8_t mic_settings_next_idle_sleep(uint8_t v);

void mic_policy_eval(const mic_settings_t *set, const mic_power_in_t *in, mic_power_out_t *out);
