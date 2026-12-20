// tests/test_mic_policy.c —— 亮屏 / 息屏 / 深睡策略的 host 测试。
#include "mic_policy.h"

#include <assert.h>
#include <stdio.h>

#define S(x) ((int64_t)(x) * 1000)
#define MIN(x) ((int64_t)(x) * 60 * 1000)

static mic_settings_t set;

static mic_power_out_t eval(mic_power_in_t in)
{
    mic_power_out_t out;
    mic_policy_eval(&set, &in, &out);
    return out;
}

static mic_power_in_t base(int64_t now)
{
    mic_power_in_t in = {
        .now_ms = now, .last_wake_ms = 0, .last_active_ms = 0, .link_change_ms = 0,
        .connected = true, .recording = false, .usb_powered = false, .hold_awake = false,
        .battery_soc = 80,
    };
    return in;
}

static void test_settings(void)
{
    mic_settings_default(&set);
    assert(set.screen_on_s == 15 && set.disc_sleep_min == 5 && set.idle_sleep_min == 30);
    mic_settings_t bad = { .screen_on_s = 7, .disc_sleep_min = 0, .idle_sleep_min = 200 };
    mic_settings_sanitize(&bad);
    assert(bad.screen_on_s == 15 && bad.disc_sleep_min == 5 && bad.idle_sleep_min == 30);
    mic_settings_t never = { .screen_on_s = 60, .disc_sleep_min = 30, .idle_sleep_min = 0 };
    mic_settings_sanitize(&never);
    assert(never.screen_on_s == 60 && never.disc_sleep_min == 30 && never.idle_sleep_min == 0);
    // 循环
    assert(mic_settings_next_screen_on(15) == 30 && mic_settings_next_screen_on(60) == 15);
    assert(mic_settings_next_disc_sleep(30) == 3);
    assert(mic_settings_next_idle_sleep(60) == 0 && mic_settings_next_idle_sleep(0) == 15);
    assert(mic_settings_next_idle_sleep(99) == 15);
}

static void test_screen(void)
{
    mic_settings_default(&set);
    assert(eval(base(S(14))).screen == MIC_SCREEN_ON);
    assert(eval(base(S(15))).screen == MIC_SCREEN_DIM);
    assert(eval(base(S(15 + MIC_DIM_S) - 1)).screen == MIC_SCREEN_DIM);
    assert(eval(base(S(15 + MIC_DIM_S))).screen == MIC_SCREEN_OFF);
    mic_power_in_t in = base(S(100));
    in.last_wake_ms = S(95);
    assert(eval(in).screen == MIC_SCREEN_ON);
    in = base(S(500));
    in.hold_awake = true;                                // 等待配对确认:常亮
    assert(eval(in).screen == MIC_SCREEN_ON);
    set.screen_on_s = 60;
    assert(eval(base(S(59))).screen == MIC_SCREEN_ON);
}

static void test_sleep(void)
{
    mic_settings_default(&set);
    // 已连接空闲:30 分钟
    mic_power_in_t in = base(MIN(30) - S(1));
    mic_power_out_t out = eval(in);
    assert(out.sleep == MIC_SLEEP_NONE && out.sleep_in_s == 1);
    in.now_ms = MIN(30);
    assert(eval(in).sleep == MIC_SLEEP_IDLE);
    // 活跃时间从最近一次使用或连接变化算起
    in.last_active_ms = MIN(10);
    assert(eval(in).sleep == MIC_SLEEP_NONE && eval(in).sleep_in_s == 600);
    in.last_active_ms = 0;
    in.link_change_ms = MIN(20);
    assert(eval(in).sleep == MIC_SLEEP_NONE);

    // 未连接:5 分钟
    in = base(MIN(5));
    in.connected = false;
    assert(eval(in).sleep == MIC_SLEEP_DISCONNECTED);
    in.link_change_ms = MIN(4);                          // 刚断开:从断开时刻重新计时
    assert(eval(in).sleep == MIC_SLEEP_NONE && eval(in).sleep_in_s == 240);

    // 收音中 / USB 供电 / 等待配对:不睡
    in = base(MIN(100));
    in.recording = true;
    out = eval(in);
    assert(out.sleep == MIC_SLEEP_NONE && out.sleep_in_s == -1);
    in = base(MIN(100));
    in.usb_powered = true;
    assert(eval(in).sleep == MIC_SLEEP_NONE && eval(in).sleep_in_s == -1);
    in = base(MIN(100));
    in.hold_awake = true;
    assert(eval(in).sleep == MIC_SLEEP_NONE);

    // 空闲休眠"从不"
    set.idle_sleep_min = 0;
    in = base(MIN(1000));
    out = eval(in);
    assert(out.sleep == MIC_SLEEP_NONE && out.sleep_in_s == -1);
    in.connected = false;                                // 未连接仍按 disc_sleep_min
    assert(eval(in).sleep == MIC_SLEEP_DISCONNECTED);
}

static void test_battery(void)
{
    mic_settings_default(&set);
    mic_power_in_t in = base(S(1));
    in.battery_soc = MIC_CUTOFF_SOC;
    in.recording = true;                                 // 电量耗尽:收音中也要保护电池
    assert(eval(in).sleep == MIC_SLEEP_LOW_BATTERY);
    in.usb_powered = true;                               // 接着 USB:不睡
    assert(eval(in).sleep == MIC_SLEEP_NONE);
    in.usb_powered = false;
    in.battery_soc = MIC_CUTOFF_SOC + 1;
    assert(eval(in).sleep == MIC_SLEEP_NONE);
    in.battery_soc = -1;                                 // 读不到电量:不当作耗尽
    assert(eval(in).sleep == MIC_SLEEP_NONE);
}

int main(void)
{
    test_settings();
    test_screen();
    test_sleep();
    test_battery();
    puts("mic_policy tests: PASS");
    return 0;
}
