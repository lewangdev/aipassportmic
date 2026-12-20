// tests/test_air_mouse.c —— 空中鼠标算法的 host 测试(设备坐标:右、上、出屏)。
#include "air_mouse.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const float BIAS[3] = { 1.5f, -2.0f, 0.8f };
static const float FLAT[3] = { 0.0f, 0.0f, 1.0f };      // 平拿,屏幕朝上
static const float UPRIGHT[3] = { 0.0f, 1.0f, 0.0f };   // 竖拿,屏幕朝自己

static uint32_t now;
static long tx, ty, twheel, tpan;
static unsigned seed = 1;

static float noise(void)
{
    seed = seed * 1103515245u + 12345u;
    return ((float)((seed >> 16) & 0x7FFF) / 32767.0f - 0.5f) * 0.4f;   // ±0.2 °/s
}

static void drain(am_t *m)
{
    am_report_t r;
    while (am_take_report(m, &r)) {
        tx += r.dx;
        ty += r.dy;
        twheel += r.wheel;
        tpan += r.pan;
    }
}

static void reset_totals(void)
{
    tx = ty = twheel = tpan = 0;
}

// 以 5 ms 步长输入 ms 毫秒的恒定角速度(设备坐标,已含零偏)。
static void feed(am_t *m, const float up[3], const float rate[3], uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 5) {
        now += 5;
        float g[3];
        for (int i = 0; i < 3; i++) g[i] = BIAS[i] + rate[i] + noise();
        am_sample_device(m, up, g, now);
        drain(m);
    }
}

static void still(am_t *m, const float up[3], uint32_t ms)
{
    const float zero[3] = { 0 };
    feed(m, up, zero, ms);
}

static void calibrated(am_t *m, const float up[3], int sens)
{
    now = 1000;
    am_init(m, sens);
    assert(am_state(m) == AM_CALIBRATING);
    still(m, up, 600);
    assert(am_state(m) == AM_ACTIVE);
    for (int i = 0; i < 3; i++) assert(fabsf(m->bias[i] - BIAS[i]) < 0.2f);
    reset_totals();
}

static void test_axis_mapping(void)
{
    const int16_t s[3] = { 100, 200, 300 };
    float d[3];
    am_sensor_to_device(s, d, 1.0f);
    assert(d[0] == 200.0f && d[1] == 100.0f && d[2] == -300.0f);
}

static void test_calibration_and_rest(void)
{
    am_t m;
    calibrated(&m, FLAT, AM_SENS_DEFAULT);
    still(&m, FLAT, 2000);
    assert(tx == 0 && ty == 0);   // 零偏被扣掉,静止不漂
    assert(am_state(&m) == AM_RESTING);
    // 拿起一动就恢复
    const float yaw[3] = { 0, 0, -20.0f };
    feed(&m, FLAT, yaw, 50);
    assert(am_state(&m) == AM_ACTIVE);
}

static void test_directions(void)
{
    am_t m;
    // 平拿:绕出屏轴(竖直)右转 → 右移
    calibrated(&m, FLAT, AM_SENS_DEFAULT);
    const float turn_right_flat[3] = { 0, 0, -30.0f };
    feed(&m, FLAT, turn_right_flat, 300);
    still(&m, FLAT, 300);
    assert(tx > 20 && labs(ty) <= 1);
    // 平拿:绕右轴正向(顶边抬起)→ 上移
    reset_totals();
    const float nod_up[3] = { 30.0f, 0, 0 };
    feed(&m, FLAT, nod_up, 300);
    still(&m, FLAT, 300);
    assert(ty < -20 && labs(tx) <= 1);

    // 竖拿:绕上轴负向 → 右移;绕右轴正向 → 上移
    calibrated(&m, UPRIGHT, AM_SENS_DEFAULT);
    const float turn_right_up[3] = { 0, -30.0f, 0 };
    feed(&m, UPRIGHT, turn_right_up, 300);
    still(&m, UPRIGHT, 300);
    assert(tx > 20 && labs(ty) <= 1);
    reset_totals();
    feed(&m, UPRIGHT, nod_up, 300);
    still(&m, UPRIGHT, 300);
    assert(ty < -20 && labs(tx) <= 1);

    // 竖拿但侧倾 40°:绕真实竖直方向转,仍然只有横向位移
    const float c = cosf(40.0f * 3.14159265f / 180.0f), s = sinf(40.0f * 3.14159265f / 180.0f);
    const float tilted_up[3] = { s, c, 0 };
    calibrated(&m, tilted_up, AM_SENS_DEFAULT);
    const float turn_right_tilted[3] = { -30.0f * s, -30.0f * c, 0 };
    feed(&m, tilted_up, turn_right_tilted, 300);
    still(&m, tilted_up, 300);
    assert(tx > 20 && labs(ty) <= 1);
}

static long move_x(int sens, float dps, uint32_t ms)
{
    am_t m;
    calibrated(&m, FLAT, sens);
    const float r[3] = { 0, 0, -dps };
    feed(&m, FLAT, r, ms);
    still(&m, FLAT, 400);
    return tx;
}

static void test_acceleration_and_sensitivity(void)
{
    // 同样转 12°:慢转精细,快转跨得远
    long slow = move_x(AM_SENS_DEFAULT, 8.0f, 1500);
    long fast = move_x(AM_SENS_DEFAULT, 120.0f, 100);
    assert(slow > 20 && slow < 80);
    assert(fast > slow * 2);
    // 灵敏度单调
    long lo = move_x(AM_SENS_MIN, 40.0f, 300);
    long hi = move_x(AM_SENS_MAX, 40.0f, 300);
    assert(hi > lo * 3);
    // 极慢的手抖不移动光标
    long tremor = move_x(AM_SENS_DEFAULT, 0.3f, 1000);
    assert(labs(tremor) <= 2);
}

static long click_run(bool press)
{
    am_t m;
    calibrated(&m, FLAT, AM_SENS_DEFAULT);
    const float r[3] = { 0, 0, -20.0f };
    feed(&m, FLAT, r, 300);
    if (press) {
        am_set_buttons(&m, AM_BTN_LEFT, now);
    }
    feed(&m, FLAT, r, 100);   // 按键带动手腕
    still(&m, FLAT, 300);
    return tx;
}

static void test_click_stabilization(void)
{
    long free_run = click_run(false);
    long clicked = click_run(true);
    assert(clicked < free_run - 15);

    // 按键状态立即上报,即使没有位移
    am_t m;
    calibrated(&m, FLAT, AM_SENS_DEFAULT);
    am_report_t r;
    am_set_buttons(&m, AM_BTN_LEFT, now);
    assert(am_take_report(&m, &r) && r.buttons == AM_BTN_LEFT && r.dx == 0);
    assert(!am_take_report(&m, &r));
    // 发送失败退回后会重发
    am_return_report(&m, &r);
    assert(am_take_report(&m, &r) && r.buttons == AM_BTN_LEFT);
    am_set_buttons(&m, 0, now);
    assert(am_take_report(&m, &r) && r.buttons == 0);
}

static void test_scroll_and_pause(void)
{
    am_t m;
    calibrated(&m, FLAT, AM_SENS_DEFAULT);
    am_set_scroll(&m, true);
    const float nod_up[3] = { 40.0f, 0, 0 };
    feed(&m, FLAT, nod_up, 500);
    still(&m, FLAT, 300);
    assert(twheel > 0 && tx == 0 && ty == 0);
    assert(am_scroll_travel(&m) > 1.0f);
    am_set_scroll(&m, false);

    reset_totals();
    am_set_scroll(&m, true);
    still(&m, FLAT, 300);
    assert(am_scroll_travel(&m) < 0.2f);   // 单击滚动键不算滚动
    am_set_scroll(&m, false);

    am_set_paused(&m, true);
    assert(am_state(&m) == AM_PAUSED);
    const float yaw[3] = { 0, 0, -60.0f };
    feed(&m, FLAT, yaw, 300);
    assert(tx == 0 && ty == 0);
    am_set_paused(&m, false);
    feed(&m, FLAT, yaw, 300);
    assert(tx > 20);
}

int main(void)
{
    test_axis_mapping();
    test_calibration_and_rest();
    test_directions();
    test_acceleration_and_sensitivity();
    test_click_stabilization();
    test_scroll_and_pause();
    printf("test_air_mouse: PASS\n");
    return 0;
}
