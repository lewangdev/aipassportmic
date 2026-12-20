// main/air_mouse.h —— 陀螺仪空中鼠标(纯 C,host 测试)。
//
// 思路:用角速度(转了多快)而不是倾角(歪了多少)控制光标,停手即停、不漂。
//   1. 轴向:把传感器轴换到设备坐标(右 / 上 / 出屏),两种拿法都适用:
//      像遥控器一样平拿、顶边指向屏幕;或竖着拿、屏幕朝自己。
//   2. 重力补偿:加速度计低通得到"上"方向 u。光标横向 = 绕 u 的角速度(左右转),
//      纵向 = 绕"水平右轴"h 的角速度(上下点头),h 是设备右轴去掉竖直分量后归一化。
//      设备歪着拿(侧倾)时光标方向依然正确。
//   3. 零偏:静止时(角速度抖动很小)持续估计陀螺仪零偏;未校准前加大死区,避免漂移。
//   4. 去抖:软死区 + One Euro 自适应滤波——慢动作强平滑(精确),快动作低延迟。
//   5. 加速曲线:慢速每度移动的像素少(点小按钮),快速增益大(一下跨屏)。
//   6. 点击稳定:按键会带动手腕;按下时撤回之前 AM_UNDO_MS 内的位移,并短暂冻结光标。
//   7. 滚动:按住滚动键时,上下点头 = 纵向滚动,左右转 = 横向滚动,光标不动。
//   8. 静置:放在桌上静止约 1 秒后自动暂停(不发报告、可省电),拿起即恢复。
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define AM_COUNTS_PER_G      8192.0f   // ±4 g
#define AM_COUNTS_PER_DPS    64.0f     // ±512 °/s

#define AM_UNDO_MS           80
#define AM_UNDO_MAX_PX       30.0f
#define AM_FREEZE_PRESS_MS   120
#define AM_FREEZE_RELEASE_MS 60
#define AM_REST_MS           1000
#define AM_SENS_MIN          1
#define AM_SENS_MAX          10
#define AM_SENS_DEFAULT      5

#define AM_BTN_LEFT   0x01
#define AM_BTN_RIGHT  0x02
#define AM_BTN_MIDDLE 0x04

typedef enum {
    AM_CALIBRATING = 0,   // 尚未得到零偏(可以移动,但死区较大)
    AM_ACTIVE,
    AM_RESTING,           // 静置自动暂停
    AM_PAUSED,            // 手动暂停
} am_state_t;

typedef struct {
    float x;
    bool init;
} am_lpf_t;

typedef struct {
    am_lpf_t x, dx;
    float last;
} am_euro_t;

typedef struct {
    float dx, dy;
    uint32_t t;
} am_hist_t;

#define AM_HIST 48

typedef struct {
    int sensitivity;
    float gain_scale;
    // 姿态与零偏(设备坐标)
    float up[3];
    float hax[3];             // 水平右轴(设备侧立时沿用上一次的值)
    bool up_init;
    float bias[3];            // °/s
    bool bias_valid;
    float g_mean[3];          // 角速度短时均值(°/s,未去零偏)
    float g_var;              // 角速度短时方差(°/s)^2
    bool g_init;
    uint32_t still_since;
    bool still;
    // 滤波
    am_euro_t fx, fy;
    // 输出累积(像素 / 滚动格)
    float acc_x, acc_y, acc_wheel, acc_pan;
    uint8_t buttons;
    bool buttons_dirty;
    // 状态
    bool resting;
    bool paused;
    bool scrolling;
    float scroll_travel;
    uint32_t freeze_until;
    uint32_t last_ms;
    bool have_last;
    am_hist_t hist[AM_HIST];
    int hist_head;
} am_t;

typedef struct {
    int16_t dx, dy;
    int8_t wheel, pan;
    uint8_t buttons;
} am_report_t;

void am_init(am_t *m, int sensitivity);
void am_set_sensitivity(am_t *m, int sensitivity);
// 传感器坐标 → 设备坐标(右、上、出屏)。纵向屏幕:右 = 传感器 Y,上 = 传感器 X,出屏 = -Z。
void am_sensor_to_device(const int16_t s[3], float out[3], float scale);
// 一帧传感器原始计数(传感器坐标)。now_ms 为本机单调时钟。
void am_sample(am_t *m, const int16_t accel[3], const int16_t gyro[3], uint32_t now_ms);
// 设备坐标下的一帧(加速度 g,角速度 °/s),供测试与 am_sample 共用。
void am_sample_device(am_t *m, const float accel_g[3], const float gyro_dps[3], uint32_t now_ms);
void am_set_buttons(am_t *m, uint8_t buttons, uint32_t now_ms);
// 按下了某个键(还不知道是不是点击):撤回按下前的手腕抖动并短暂冻结光标。
void am_brace(am_t *m, uint32_t now_ms);
void am_set_scroll(am_t *m, bool on);
void am_set_paused(am_t *m, bool paused);
// 取出待发送的整数位移(余数保留)。没有可发内容时返回 false。
bool am_take_report(am_t *m, am_report_t *out);
// 发送失败时把报告退回累积器。
void am_return_report(am_t *m, const am_report_t *r);
am_state_t am_state(const am_t *m);
// 本次滚动键按住期间的累计滚动量(格)。
float am_scroll_travel(const am_t *m);
