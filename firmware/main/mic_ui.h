// main/mic_ui.h —— 无线麦克风界面:麦克风页 / 设备状态页 / 省电设置页 + 休眠提示。
//
// 所有 LVGL 对象只在 LVGL 任务(lv_timer 回调)或持 bsp_lvgl_lock() 时访问。
#pragma once

#include <stdbool.h>

#include "bsp_button.h"
#include "esp_err.h"
#include "mic_policy.h"

// 须在 bsp_lvgl_init() 之后、持锁调用。
esp_err_t mic_ui_init(void);

// 输入任务调用(内部加锁)。返回 true 表示界面已处理该事件,不再交给核心。
bool mic_ui_key(bsp_btn_t btn, bsp_btn_ev_t ev);

// 当前是否在麦克风主页(无锁读取,仅用于按键分流)。
bool mic_ui_on_home(void);

// 息屏时调用:回到麦克风页、关掉临时界面(内部加锁)。
void mic_ui_reset(void);

// 显示/隐藏全屏休眠提示(内部加锁)。
void mic_ui_show_sleep(mic_sleep_reason_t reason);
