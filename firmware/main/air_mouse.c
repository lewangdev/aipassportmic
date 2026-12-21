// main/air_mouse.c —— 陀螺仪空中鼠标算法,见 air_mouse.h。
#include "air_mouse.h"

#include <math.h>
#include <string.h>

#define AM_PI 3.14159265f

// 姿态与统计
#define UP_TAU_S        0.25f   // 重力方向低通
#define STAT_TAU_S      0.15f   // 角速度均值 / 方差窗口
#define GAP_RESET_MS    100     // 采样中断超过此值时重置滤波器
// 静止判定(零偏学习 + 静置暂停)
#define STILL_STD_DPS   0.6f    // 角速度抖动标准差上限
#define STILL_NEAR_DPS  2.0f    // 已校准:均值离零偏不超过此值
#define STILL_INST_DPS  3.0f    // 单帧偏离零偏超过此值立即视为在动
#define STILL_MAX_DPS   8.0f    // 未校准:零偏量级的合理上限
#define BIAS_SETTLE_MS  300
#define BIAS_RATE       0.05f
// 去抖与滤波
#define DEAD_CAL_DPS    0.5f
#define DEAD_UNCAL_DPS  2.0f
#define EURO_MIN_HZ     1.5f
#define EURO_BETA       0.01f
#define EURO_D_HZ       1.0f
// 加速曲线(像素 / 度)
#define SLOW_DPS        6.0f
#define FAST_DPS        60.0f
#define GAIN_SLOW       4.0f
#define GAIN_FAST       16.0f
// 滚动(格 / 度)
#define SCROLL_PER_DEG  0.12f
#define SCROLL_DEAD_DPS 3.0f

static float dot3(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static float norm3(const float a[3])
{
    return sqrtf(dot3(a, a));
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static bool time_before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static float lpf_alpha(float cutoff_hz, float dt)
{
    float tau = 1.0f / (2.0f * AM_PI * cutoff_hz);
    return 1.0f / (1.0f + tau / dt);
}

static float lpf(am_lpf_t *f, float x, float alpha)
{
    if (!f->init) {
        f->x = x;
        f->init = true;
    } else {
        f->x += alpha * (x - f->x);
    }
    return f->x;
}

static float euro(am_euro_t *e, float x, float dt)
{
    float d = e->x.init ? (x - e->last) / dt : 0.0f;
    e->last = x;
    float ed = lpf(&e->dx, d, lpf_alpha(EURO_D_HZ, dt));
    float cutoff = EURO_MIN_HZ + EURO_BETA * fabsf(ed);
    return lpf(&e->x, x, lpf_alpha(cutoff, dt));
}

static void reset_filters(am_t *m)
{
    memset(&m->fx, 0, sizeof(m->fx));
    memset(&m->fy, 0, sizeof(m->fy));
}

static void clear_hist(am_t *m)
{
    memset(m->hist, 0, sizeof(m->hist));
    m->hist_head = 0;
}

void am_set_sensitivity(am_t *m, int sensitivity)
{
    if (sensitivity < AM_SENS_MIN || sensitivity > AM_SENS_MAX) {
        sensitivity = AM_SENS_DEFAULT;
    }
    m->sensitivity = sensitivity;
    m->gain_scale = powf(1.2f, (float)(sensitivity - AM_SENS_DEFAULT));
}

void am_init(am_t *m, int sensitivity)
{
    memset(m, 0, sizeof(*m));
    m->hax[0] = 1.0f;
    am_set_sensitivity(m, sensitivity);
}

void am_sensor_to_device(const int16_t s[3], float out[3], float scale)
{
    out[0] = (float)s[1] / scale;
    out[1] = (float)s[0] / scale;
    out[2] = -(float)s[2] / scale;
}

void am_sample(am_t *m, const int16_t accel[3], const int16_t gyro[3], uint32_t now_ms)
{
    float a[3], g[3];
    am_sensor_to_device(accel, a, AM_COUNTS_PER_G);
    am_sensor_to_device(gyro, g, AM_COUNTS_PER_DPS);
    am_sample_device(m, a, g, now_ms);
}

static void update_up(am_t *m, const float a[3], float dt)
{
    float n = norm3(a);
    if (n < 0.5f || n > 1.5f) {
        return;   // 剧烈甩动或失重:不更新重力方向
    }
    if (!m->up_init) {
        for (int i = 0; i < 3; i++) {
            m->up[i] = a[i] / n;
        }
        m->up_init = true;
    } else {
        float k = dt / (UP_TAU_S + dt);
        for (int i = 0; i < 3; i++) {
            m->up[i] += k * (a[i] / n - m->up[i]);
        }
        float un = norm3(m->up);
        for (int i = 0; i < 3; i++) {
            m->up[i] /= un;
        }
    }
    // 水平右轴 = 设备右轴去掉竖直分量。设备侧立(右轴接近竖直)时沿用上一次。
    float h[3] = {1.0f - m->up[0] * m->up[0], -m->up[0] * m->up[1], -m->up[0] * m->up[2]};
    float hn = norm3(h);
    if (hn > 0.3f) {
        for (int i = 0; i < 3; i++) {
            m->hax[i] = h[i] / hn;
        }
    }
}

static void update_stats(am_t *m, const float g[3], float dt, uint32_t now)
{
    if (!m->g_init) {
        memcpy(m->g_mean, g, sizeof(m->g_mean));
        m->g_var = 1.0f;
        m->g_init = true;
    } else {
        float k = dt / (STAT_TAU_S + dt);
        float d[3] = {g[0] - m->g_mean[0], g[1] - m->g_mean[1], g[2] - m->g_mean[2]};
        for (int i = 0; i < 3; i++) {
            m->g_mean[i] += k * d[i];
        }
        m->g_var = (1.0f - k) * (m->g_var + k * dot3(d, d));
    }

    bool still = sqrtf(m->g_var) < STILL_STD_DPS;
    if (still && m->bias_valid) {
        float dm[3] = {m->g_mean[0] - m->bias[0], m->g_mean[1] - m->bias[1], m->g_mean[2] - m->bias[2]};
        float di[3] = {g[0] - m->bias[0], g[1] - m->bias[1], g[2] - m->bias[2]};
        still = norm3(dm) < STILL_NEAR_DPS && norm3(di) < STILL_INST_DPS;
    } else if (still) {
        still = norm3(m->g_mean) < STILL_MAX_DPS;
    }

    if (still && !m->still) {
        m->still_since = now;
    }
    m->still = still;
    if (!still) {
        m->resting = false;
        return;
    }
    uint32_t held = now - m->still_since;
    if (held >= BIAS_SETTLE_MS) {
        if (!m->bias_valid) {
            memcpy(m->bias, m->g_mean, sizeof(m->bias));
            m->bias_valid = true;
        } else {
            for (int i = 0; i < 3; i++) {
                m->bias[i] += BIAS_RATE * (m->g_mean[i] - m->bias[i]);
            }
        }
    }
    if (held >= AM_REST_MS && m->bias_valid && !m->resting) {
        m->resting = true;
        reset_filters(m);
    }
}

void am_sample_device(am_t *m, const float accel_g[3], const float gyro_dps[3], uint32_t now_ms)
{
    if (!m->have_last || now_ms - m->last_ms > GAP_RESET_MS) {
        m->have_last = true;
        m->last_ms = now_ms;
        reset_filters(m);
        update_up(m, accel_g, 0.005f);
        return;
    }
    uint32_t dms = now_ms - m->last_ms;
    if (dms == 0) {
        return;
    }
    m->last_ms = now_ms;
    float dt = (float)dms / 1000.0f;

    update_up(m, accel_g, dt);
    update_stats(m, gyro_dps, dt, now_ms);
    if (!m->up_init || m->resting) {
        return;
    }

    float w[3];
    for (int i = 0; i < 3; i++) {
        w[i] = gyro_dps[i] - (m->bias_valid ? m->bias[i] : 0.0f);
    }
    // 屏幕坐标:x 向右、y 向下。右转(绕上轴负向)= 右移;抬头(绕水平右轴正向)= 上移。
    float vx = -dot3(w, m->up);
    float vy = -dot3(w, m->hax);

    float r2 = vx * vx + vy * vy;
    float d = m->bias_valid ? DEAD_CAL_DPS : DEAD_UNCAL_DPS;
    float k = r2 / (r2 + d * d);
    vx = euro(&m->fx, vx * k, dt);
    vy = euro(&m->fy, vy * k, dt);

    if (m->scrolling) {
        float sx = fabsf(vx) > SCROLL_DEAD_DPS ? vx - copysignf(SCROLL_DEAD_DPS, vx) : 0.0f;
        float sy = fabsf(vy) > SCROLL_DEAD_DPS ? vy - copysignf(SCROLL_DEAD_DPS, vy) : 0.0f;
        float pan = sx * dt * SCROLL_PER_DEG;
        float wheel = -sy * dt * SCROLL_PER_DEG;   // 抬头 = 向上滚
        m->acc_pan += pan;
        m->acc_wheel += wheel;
        m->scroll_travel += fabsf(pan) + fabsf(wheel);
        return;
    }
    if (m->paused || time_before(now_ms, m->freeze_until)) {
        return;
    }

    float speed = sqrtf(vx * vx + vy * vy);
    float t = clampf((speed - SLOW_DPS) / (FAST_DPS - SLOW_DPS), 0.0f, 1.0f);
    t = t * t * (3.0f - 2.0f * t);
    float gain = (GAIN_SLOW + t * (GAIN_FAST - GAIN_SLOW)) * m->gain_scale;
    float px = vx * dt * gain;
    float py = vy * dt * gain;
    m->acc_x += px;
    m->acc_y += py;
    m->hist[m->hist_head] = (am_hist_t){px, py, now_ms};
    m->hist_head = (m->hist_head + 1) % AM_HIST;
}

void am_brace(am_t *m, uint32_t now_ms)
{
    // 按键时手腕会带动设备:撤回按下前一小段位移,再短暂冻结。
    float sx = 0.0f, sy = 0.0f;
    for (int i = 0; i < AM_HIST; i++) {
        if (m->hist[i].t != 0 && now_ms - m->hist[i].t <= AM_UNDO_MS) {
            sx += m->hist[i].dx;
            sy += m->hist[i].dy;
        }
    }
    if (sqrtf(sx * sx + sy * sy) <= AM_UNDO_MAX_PX) {
        m->acc_x -= sx;
        m->acc_y -= sy;
    }
    clear_hist(m);
    m->freeze_until = now_ms + AM_FREEZE_PRESS_MS;
    m->resting = false;
}

void am_set_buttons(am_t *m, uint8_t buttons, uint32_t now_ms)
{
    if (buttons == m->buttons) {
        return;
    }
    uint8_t pressed = buttons & (uint8_t)~m->buttons;
    if (pressed) {
        am_brace(m, now_ms);
    } else {
        clear_hist(m);
        m->freeze_until = now_ms + AM_FREEZE_RELEASE_MS;
    }
    m->buttons = buttons;
    m->buttons_dirty = true;
}

void am_set_scroll(am_t *m, bool on)
{
    if (on == m->scrolling) {
        return;
    }
    m->scrolling = on;
    m->acc_wheel = 0.0f;
    m->acc_pan = 0.0f;
    if (on) {
        m->scroll_travel = 0.0f;
        m->resting = false;
    }
}

void am_set_paused(am_t *m, bool paused)
{
    m->paused = paused;
    m->acc_x = 0.0f;
    m->acc_y = 0.0f;
    clear_hist(m);
}

static float take(float *acc, float lim)
{
    float v = truncf(clampf(*acc, -lim, lim));
    *acc -= v;
    return v;
}

bool am_take_report(am_t *m, am_report_t *out)
{
    out->dx = (int16_t)take(&m->acc_x, 32767.0f);
    out->dy = (int16_t)take(&m->acc_y, 32767.0f);
    out->wheel = (int8_t)take(&m->acc_wheel, 127.0f);
    out->pan = (int8_t)take(&m->acc_pan, 127.0f);
    out->buttons = m->buttons;
    bool any = out->dx || out->dy || out->wheel || out->pan || m->buttons_dirty;
    m->buttons_dirty = false;
    return any;
}

void am_return_report(am_t *m, const am_report_t *r)
{
    m->acc_x += r->dx;
    m->acc_y += r->dy;
    m->acc_wheel += r->wheel;
    m->acc_pan += r->pan;
    m->buttons_dirty = true;
}

am_state_t am_state(const am_t *m)
{
    if (m->paused) {
        return AM_PAUSED;
    }
    if (m->resting) {
        return AM_RESTING;
    }
    return m->bias_valid ? AM_ACTIVE : AM_CALIBRATING;
}

float am_scroll_travel(const am_t *m)
{
    return m->scroll_travel;
}
