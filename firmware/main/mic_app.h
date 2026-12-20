// main/mic_app.h —— 应用外壳(main.c)提供给界面的接口:省电设置、电源状态、手动休眠。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "mic_policy.h"

void mic_app_settings_get(mic_settings_t *out);
// 修改并持久化到 NVS。
void mic_app_settings_set(const mic_settings_t *in);
// 当前省电策略评估结果(界面显示"多久后休眠"、是否 USB 供电)。
void mic_app_power_status(mic_power_out_t *out, bool *usb_powered);
// 请求立即进入深睡(设置页"立即休眠")。
void mic_app_request_sleep(void);
