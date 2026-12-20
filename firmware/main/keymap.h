// main/keymap.h —— 键盘模式:三个按键的键位表与手势识别(纯 C,host 测试)。
//
// 三个键共用一个 ADC 引脚,不能同时按,所以每个键靠手势区分动作:
//   单击  CLICK   按下后在 KM_HOLD_MS 内松开
//   双击  DOUBLE  松开后 KM_DOUBLE_GAP_MS 内再按一次
//   长按  HOLD    按住超过 KM_HOLD_MS;键盘键在松开时才抬起(按住期间系统自动连发)
// ▲ 的长按固定用于切换模式,不能映射。
//
// 一个键只映射了单击(没有双击、长按)时直接透传:按下即按下、松开即松开,延迟最低,
// 按住还能自动连发。映射了双击或长按的键要等手势判定完才发出单击。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KM_KEYS      3          // 与 bsp_btn_t 顺序一致:▲ ▼ OK
#define KM_GESTURES  3
#define KM_WIRE_SIZE (KM_KEYS * KM_GESTURES * 4)

#define KM_HOLD_MS        450
#define KM_DOUBLE_GAP_MS  260

typedef enum { KM_KEY_UP = 0, KM_KEY_DOWN, KM_KEY_OK } km_key_t;
typedef enum { KM_G_CLICK = 0, KM_G_DOUBLE, KM_G_HOLD } km_gesture_t;

typedef enum {
    KM_NONE = 0,
    KM_KEYBOARD = 1,    // code = HID 键盘页用法(0x04 A … 0x52 ↑),mods = HID 修饰键位
    KM_CONSUMER = 2,    // code = HID 消费类用法(0xCD 播放/暂停、0xE9 音量+ …)
    KM_MIC = 3,         // 开 / 关麦
    KM_TYPE_COUNT,
} km_type_t;

// HID 修饰键位(左侧)
#define KM_MOD_CTRL   0x01
#define KM_MOD_SHIFT  0x02
#define KM_MOD_ALT    0x04
#define KM_MOD_GUI    0x08

typedef struct {
    uint8_t type;
    uint8_t mods;
    uint16_t code;
} km_action_t;

typedef struct {
    km_action_t a[KM_KEYS][KM_GESTURES];
} km_map_t;

void km_default(km_map_t *m);
bool km_reserved(km_key_t key, km_gesture_t g);
// 非法类型、保留位、越界用法清成 KM_NONE。
void km_sanitize(km_map_t *m);
// 线格式:按 [键][手势] 顺序,每项 4 字节 type, mods, code(小端)。
void km_encode(const km_map_t *m, uint8_t out[KM_WIRE_SIZE]);
bool km_decode(km_map_t *m, const uint8_t *in, size_t len);
// 屏幕上显示的简短名称(只用 ASCII 与已在字库里的少量中文)。
void km_label(const km_action_t *a, char *out, size_t cap);

// ---- 手势识别 ----

typedef struct {
    void (*key)(void *ctx, uint8_t mods, uint16_t code, bool down);
    void (*consumer)(void *ctx, uint16_t code, bool down);
    void (*mic)(void *ctx);
    void (*mode)(void *ctx);        // ▲ 长按
} km_sink_t;

typedef struct {
    bool down;
    bool second;          // 这次按下是双击的第二下
    bool hold_fired;
    bool pending_click;   // 等待可能的第二下
    bool passthrough;     // 这次按下按透传处理(按下时就决定,中途改键位也不影响抬起)
    uint32_t t_down;
    uint32_t t_release;
} km_keystate_t;

typedef struct {
    km_map_t map;
    km_sink_t sink;
    void *ctx;
    km_keystate_t k[KM_KEYS];
} km_engine_t;

void km_engine_init(km_engine_t *e, const km_map_t *map, const km_sink_t *sink, void *ctx);
void km_engine_set_map(km_engine_t *e, const km_map_t *map);
void km_engine_press(km_engine_t *e, km_key_t key, uint32_t now_ms);
void km_engine_release(km_engine_t *e, km_key_t key, uint32_t now_ms);
void km_engine_tick(km_engine_t *e, uint32_t now_ms);
// 有待定的手势(需要继续 tick)时返回 true。
bool km_engine_busy(const km_engine_t *e);
// 抬起所有按住的键、丢弃待定手势(切换模式 / 休眠前调用)。
void km_engine_reset(km_engine_t *e);
