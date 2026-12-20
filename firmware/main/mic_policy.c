// main/mic_policy.c —— 省电策略(纯逻辑)。
#include "mic_policy.h"

#include <stddef.h>

static const uint8_t SCREEN_ON_OPTS[] = { 15, 30, 60 };
static const uint8_t DISC_SLEEP_OPTS[] = { 3, 5, 10, 30 };
static const uint8_t IDLE_SLEEP_OPTS[] = { 15, 30, 60, 0 };   // 0 = 从不

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

void mic_settings_default(mic_settings_t *s)
{
    s->screen_on_s = 15;
    s->disc_sleep_min = 5;
    s->idle_sleep_min = 30;
}

static bool in_opts(const uint8_t *opts, size_t n, uint8_t v)
{
    for (size_t i = 0; i < n; i++) {
        if (opts[i] == v) return true;
    }
    return false;
}

static uint8_t next_opt(const uint8_t *opts, size_t n, uint8_t v)
{
    for (size_t i = 0; i < n; i++) {
        if (opts[i] == v) return opts[(i + 1) % n];
    }
    return opts[0];
}

void mic_settings_sanitize(mic_settings_t *s)
{
    mic_settings_t d;
    mic_settings_default(&d);
    if (!in_opts(SCREEN_ON_OPTS, COUNT(SCREEN_ON_OPTS), s->screen_on_s)) s->screen_on_s = d.screen_on_s;
    if (!in_opts(DISC_SLEEP_OPTS, COUNT(DISC_SLEEP_OPTS), s->disc_sleep_min)) s->disc_sleep_min = d.disc_sleep_min;
    if (!in_opts(IDLE_SLEEP_OPTS, COUNT(IDLE_SLEEP_OPTS), s->idle_sleep_min)) s->idle_sleep_min = d.idle_sleep_min;
}

uint8_t mic_settings_next_screen_on(uint8_t v) { return next_opt(SCREEN_ON_OPTS, COUNT(SCREEN_ON_OPTS), v); }
uint8_t mic_settings_next_disc_sleep(uint8_t v) { return next_opt(DISC_SLEEP_OPTS, COUNT(DISC_SLEEP_OPTS), v); }
uint8_t mic_settings_next_idle_sleep(uint8_t v) { return next_opt(IDLE_SLEEP_OPTS, COUNT(IDLE_SLEEP_OPTS), v); }

static int64_t max64(int64_t a, int64_t b) { return a > b ? a : b; }

void mic_policy_eval(const mic_settings_t *set, const mic_power_in_t *in, mic_power_out_t *out)
{
    out->sleep = MIC_SLEEP_NONE;
    out->sleep_in_s = -1;

    // ---- 屏幕 ----
    int64_t on_ms = (int64_t)set->screen_on_s * 1000;
    int64_t since_wake = in->now_ms - in->last_wake_ms;
    if (in->hold_awake || since_wake < on_ms) {
        out->screen = MIC_SCREEN_ON;
    } else if (since_wake < on_ms + (int64_t)MIC_DIM_S * 1000) {
        out->screen = MIC_SCREEN_DIM;
    } else {
        out->screen = MIC_SCREEN_OFF;
    }

    // ---- 深睡 ----
    if (in->usb_powered || in->hold_awake) return;
    if (in->battery_soc >= 0 && in->battery_soc <= MIC_CUTOFF_SOC) {
        // 电量耗尽:即使在收音也要保护电池(调用方先结束收音)。
        out->sleep = MIC_SLEEP_LOW_BATTERY;
        out->sleep_in_s = 0;
        return;
    }
    if (in->recording) return;

    int64_t since, limit_ms;
    mic_sleep_reason_t reason;
    if (!in->connected) {
        since = max64(in->last_active_ms, in->link_change_ms);
        limit_ms = (int64_t)set->disc_sleep_min * 60 * 1000;
        reason = MIC_SLEEP_DISCONNECTED;
    } else {
        if (set->idle_sleep_min == 0) return;
        since = max64(in->last_active_ms, in->link_change_ms);
        limit_ms = (int64_t)set->idle_sleep_min * 60 * 1000;
        reason = MIC_SLEEP_IDLE;
    }
    int64_t left_ms = since + limit_ms - in->now_ms;
    if (left_ms <= 0) {
        out->sleep = reason;
        out->sleep_in_s = 0;
    } else {
        out->sleep_in_s = (int32_t)((left_ms + 999) / 1000);
    }
}
