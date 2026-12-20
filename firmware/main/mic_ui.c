// main/mic_ui.c —— 无线麦克风界面。
//
// 深色界面,一屏只讲一件事:
//   麦克风页  中央大圆盘就是麦克风:关闭时灰色,收音时变红,外圈随音量跳动;
//             下方显示状态 / 收音计时与是否在推流,底部是按键提示或临时提示。
//   设备状态  连接、加密、信号、电量、供电、累计收音、MAC、固件。
//   键盘页    键盘模式的主页:三个键当前的单击 / 双击 / 长按动作,刚触发的动作高亮。
//   鼠标页    鼠标模式的主页:光标状态与按键说明。
//   省电设置  亮屏时长、未连接休眠、空闲休眠、立即休眠;底部显示还有多久自动休眠。
// 顶栏(所有页面):左侧蓝牙状态,右侧电量(USB 供电时带闪电)。
#include "mic_ui.h"

#include "bsp_display.h"
#include "input_ctrl.h"
#include "mic_app.h"
#include "mic_core.h"
#include "lvgl.h"

#include <stdio.h>
#include <string.h>

#include "esp_timer.h"

LV_FONT_DECLARE(mic_font_16);
LV_FONT_DECLARE(mic_font_24);
LV_FONT_DECLARE(mic_font_num);

// ---- 配色 ----
#define C_BG        0x0B0F14
#define C_CARD      0x161D26
#define C_TRACK     0x232C38
#define C_TEXT      0xE8EDF2
#define C_SUB       0x8A96A3
#define C_DIM       0x56616E
#define C_GREEN     0x3DDC84
#define C_BLUE      0x4C9AFF
#define C_RED       0xFF4D4F
#define C_RED_DARK  0x3A1418
#define C_AMBER     0xFFB020
#define C_AMBER_DK  0x3A2A10

#define UI_PERIOD_MS     100
#define PAGE_RETURN_MS   20000    // 非麦克风页无操作自动返回

typedef enum {
    PAGE_MIC = 0,
    PAGE_INFO,
    PAGE_POWER,
    PAGE_KEYS,
    PAGE_MOUSE,
    PAGE_COUNT,
} page_t;

enum {
    ITEM_SCREEN = 0,
    ITEM_DISC,
    ITEM_IDLE,
    ITEM_SLEEP_NOW,
    ITEM_BACK,
    ITEM_COUNT,
};

static lv_font_t s_f16;     // 中文 16px,回退 Montserrat 14(LV_SYMBOL_* 图标)
static lv_font_t s_f24;

static lv_obj_t *s_scr;
static lv_obj_t *s_pages[PAGE_COUNT];
static volatile page_t s_page = PAGE_MIC;
static int64_t s_page_key_ms;

// 顶栏
static lv_obj_t *s_bt_icon, *s_link_lbl;
static lv_obj_t *s_bat_body, *s_bat_fill, *s_bat_nub, *s_bat_lbl, *s_bat_usb;

// 麦克风页
static lv_obj_t *s_ring, *s_disk;
static lv_obj_t *s_mic_parts[4];   // 话筒头、支架、立杆、底座
static lv_obj_t *s_title, *s_timer, *s_sub, *s_hint;
static int s_level_shown;

// 状态页
#define INFO_ROWS 8
static lv_obj_t *s_info_val[INFO_ROWS];

// 设置页
static lv_obj_t *s_items[ITEM_COUNT];
static lv_obj_t *s_item_val[ITEM_COUNT];
static lv_obj_t *s_power_note;
static int s_cursor;

// 键盘页 / 鼠标页
static lv_obj_t *s_key_act[KM_KEYS];
static lv_obj_t *s_key_hint;
static lv_obj_t *s_ms_disk, *s_ms_icon, *s_ms_title, *s_ms_sub, *s_ms_hint;

// 浮层
static lv_obj_t *s_bind_modal;
static lv_obj_t *s_sleep_layer, *s_sleep_reason;
static bool s_sleep_shown;

// ---------------------------------------------------------------- 小工具

static void set_text(lv_obj_t *label, const char *text)
{
    const char *cur = lv_label_get_text(label);
    if (cur && strcmp(cur, text) == 0) return;   // 不变就不重绘(省电)
    lv_label_set_text(label, text);
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
    if (lv_obj_is_hidden(obj) == hidden) return;
    lv_obj_set_hidden(obj, hidden);
}

static void set_bg(lv_obj_t *obj, uint32_t color)
{
    lv_color_t c = lv_color_hex(color);
    if (lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), c)) return;
    lv_obj_set_style_bg_color(obj, c, LV_PART_MAIN);
}

static void set_color(lv_obj_t *label, uint32_t color)
{
    lv_color_t c = lv_color_hex(color);
    if (lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN), c)) return;
    lv_obj_set_style_text_color(label, c, LV_PART_MAIN);
}

static void set_arc_main(lv_obj_t *arc, uint32_t color)
{
    lv_color_t c = lv_color_hex(color);
    if (lv_color_eq(lv_obj_get_style_arc_color(arc, LV_PART_MAIN), c)) return;
    lv_obj_set_style_arc_color(arc, c, LV_PART_MAIN);
}

static void set_border(lv_obj_t *obj, int width)
{
    if (lv_obj_get_style_border_width(obj, LV_PART_MAIN) == width) return;
    lv_obj_set_style_border_width(obj, width, LV_PART_MAIN);
}

static lv_obj_t *box(lv_obj_t *parent, int w, int h, int radius, uint32_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *page_create(void)
{
    lv_obj_t *p = lv_obj_create(s_scr);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, 240, 320);
    lv_obj_set_scrollable(p, false);
    lv_obj_set_clickable(p, false);
    return p;
}

static void fmt_duration(char *out, size_t cap, uint32_t s)
{
    if (s >= 3600) snprintf(out, cap, "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
                            (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(out, cap, "%02lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

// ---------------------------------------------------------------- 构建

static void build_topbar(void)
{
    s_bt_icon = label(s_scr, &lv_font_montserrat_14, C_DIM, LV_SYMBOL_BLUETOOTH);
    lv_obj_set_pos(s_bt_icon, 26, 17);
    s_link_lbl = label(s_scr, &s_f16, C_SUB, "");
    lv_obj_set_pos(s_link_lbl, 42, 14);

    s_bat_lbl = label(s_scr, &s_f16, C_TEXT, "");
    lv_obj_align(s_bat_lbl, LV_ALIGN_TOP_RIGHT, -24, 14);
    s_bat_body = box(s_scr, 24, 12, 3, C_BG);
    lv_obj_set_style_border_width(s_bat_body, 2, 0);
    lv_obj_set_style_border_color(s_bat_body, lv_color_hex(C_SUB), 0);
    s_bat_fill = box(s_bat_body, 16, 6, 1, C_GREEN);
    lv_obj_set_pos(s_bat_fill, 2, 1);
    s_bat_nub = box(s_scr, 2, 5, 1, C_SUB);
    s_bat_usb = label(s_scr, &lv_font_montserrat_14, C_AMBER, LV_SYMBOL_CHARGE);
}

static void build_mic_glyph(lv_obj_t *parent)
{
    // 话筒头:圆角胶囊
    s_mic_parts[0] = box(parent, 24, 40, 12, C_SUB);
    lv_obj_align(s_mic_parts[0], LV_ALIGN_CENTER, 0, -10);
    // 支架:下半圆弧
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_set_size(arc, 44, 44);
    lv_obj_align(arc, LV_ALIGN_CENTER, 0, -6);
    lv_arc_set_bg_angles(arc, 0, 180);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(arc, false);
    lv_obj_set_style_arc_width(arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(C_SUB), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(arc, 0, LV_PART_MAIN);
    s_mic_parts[1] = arc;
    // 立杆与底座
    s_mic_parts[2] = box(parent, 4, 10, 2, C_SUB);
    lv_obj_align(s_mic_parts[2], LV_ALIGN_CENTER, 0, 21);
    s_mic_parts[3] = box(parent, 22, 4, 2, C_SUB);
    lv_obj_align(s_mic_parts[3], LV_ALIGN_CENTER, 0, 27);
}

static void set_glyph_color(uint32_t color)
{
    set_bg(s_mic_parts[0], color);
    set_arc_main(s_mic_parts[1], color);
    set_bg(s_mic_parts[2], color);
    set_bg(s_mic_parts[3], color);
}

static void build_mic_page(lv_obj_t *p)
{
    s_ring = lv_arc_create(p);
    lv_obj_set_size(s_ring, 148, 148);
    lv_obj_align(s_ring, LV_ALIGN_TOP_MID, 0, 52);
    lv_arc_set_rotation(s_ring, 270);
    lv_arc_set_bg_angles(s_ring, 0, 360);
    lv_arc_set_range(s_ring, 0, 100);
    lv_arc_set_value(s_ring, 0);
    lv_obj_remove_style(s_ring, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(s_ring, false);
    lv_obj_set_style_arc_width(s_ring, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_ring, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_ring, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_ring, lv_color_hex(C_RED), LV_PART_INDICATOR);

    s_disk = box(p, 112, 112, LV_RADIUS_CIRCLE, C_CARD);
    lv_obj_align_to(s_disk, s_ring, LV_ALIGN_CENTER, 0, 0);
    build_mic_glyph(s_disk);

    s_title = label(p, &s_f24, C_TEXT, "");
    lv_obj_align(s_title, LV_ALIGN_TOP_MID, 0, 210);
    s_timer = label(p, &mic_font_num, C_TEXT, "00:00");
    lv_obj_align(s_timer, LV_ALIGN_TOP_MID, 0, 204);
    lv_obj_set_hidden(s_timer, true);
    s_sub = label(p, &s_f16, C_SUB, "");
    lv_obj_align(s_sub, LV_ALIGN_TOP_MID, 0, 250);

    s_hint = label(p, &s_f16, C_DIM, "");
    lv_obj_set_width(s_hint, 200);
    lv_label_set_long_mode(s_hint, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_hint, LV_ALIGN_TOP_MID, 0, 282);
}

static const char *INFO_NAMES[INFO_ROWS] = {
    "连接", "加密", "信号", "电量", "供电", "累计收音", "MAC", "固件",
};

static void build_info_page(lv_obj_t *p)
{
    lv_obj_t *t = label(p, &s_f24, C_TEXT, "设备状态");
    lv_obj_set_pos(t, 24, 44);
    for (int i = 0; i < INFO_ROWS; i++) {
        int y = 84 + i * 23;
        lv_obj_t *k = label(p, &s_f16, C_SUB, INFO_NAMES[i]);
        lv_obj_set_pos(k, 24, y);
        s_info_val[i] = label(p, &s_f16, C_TEXT, "-");
        lv_obj_align(s_info_val[i], LV_ALIGN_TOP_RIGHT, -24, y);
    }
    lv_obj_t *h = label(p, &s_f16, C_DIM, LV_SYMBOL_UP " " LV_SYMBOL_DOWN " 翻页   OK 开关麦");
    lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 282);
}

static const char *ITEM_NAMES[ITEM_COUNT] = {
    "亮屏时长", "未连接时休眠", "连接空闲休眠", "立即休眠", "返回",
};

static void build_power_page(lv_obj_t *p)
{
    lv_obj_t *t = label(p, &s_f24, C_TEXT, "省电设置");
    lv_obj_set_pos(t, 24, 44);
    for (int i = 0; i < ITEM_COUNT; i++) {
        s_items[i] = box(p, 200, 30, 8, C_BG);
        lv_obj_set_style_border_color(s_items[i], lv_color_hex(C_BLUE), 0);
        lv_obj_set_pos(s_items[i], 20, 82 + i * 34);
        lv_obj_t *k = label(s_items[i], &s_f16, C_TEXT, ITEM_NAMES[i]);
        lv_obj_align(k, LV_ALIGN_LEFT_MID, 10, 0);
        s_item_val[i] = label(s_items[i], &s_f16, C_SUB, "");
        lv_obj_align(s_item_val[i], LV_ALIGN_RIGHT_MID, -10, 0);
    }
    s_power_note = label(p, &s_f16, C_SUB, "");
    lv_obj_align(s_power_note, LV_ALIGN_TOP_MID, 0, 256);
    lv_obj_t *h = label(p, &s_f16, C_DIM, LV_SYMBOL_UP " " LV_SYMBOL_DOWN " 选择   OK 修改");
    lv_obj_align(h, LV_ALIGN_TOP_MID, 0, 282);
}

static void build_keys_page(lv_obj_t *p)
{
    static const char *const ICONS[KM_KEYS] = { LV_SYMBOL_UP, LV_SYMBOL_DOWN, "OK" };
    lv_obj_t *t = label(p, &s_f24, C_TEXT, "键盘模式");
    lv_obj_set_pos(t, 24, 42);
    for (int i = 0; i < KM_KEYS; i++) {
        lv_obj_t *card = box(p, 200, 64, 10, C_CARD);
        lv_obj_set_pos(card, 20, 74 + i * 68);
        lv_obj_t *k = label(card, &s_f16, C_BLUE, ICONS[i]);
        lv_obj_align(k, LV_ALIGN_LEFT_MID, 12, 0);
        s_key_act[i] = label(card, &s_f16, C_TEXT, "");
        lv_obj_set_width(s_key_act[i], 150);
        lv_label_set_long_mode(s_key_act[i], LV_LABEL_LONG_CLIP);
        lv_obj_align(s_key_act[i], LV_ALIGN_LEFT_MID, 44, 0);
    }
    s_key_hint = label(p, &s_f16, C_DIM, "");
    lv_obj_align(s_key_hint, LV_ALIGN_TOP_MID, 0, 284);
}

static void build_mouse_page(lv_obj_t *p)
{
    s_ms_disk = box(p, 96, 96, LV_RADIUS_CIRCLE, C_CARD);
    lv_obj_align(s_ms_disk, LV_ALIGN_TOP_MID, 0, 50);
    s_ms_icon = label(s_ms_disk, &s_f24, C_TEXT, "");
    lv_obj_align(s_ms_icon, LV_ALIGN_CENTER, 0, 0);
    s_ms_title = label(p, &s_f24, C_TEXT, "");
    lv_obj_align(s_ms_title, LV_ALIGN_TOP_MID, 0, 156);
    s_ms_sub = label(p, &s_f16, C_SUB, "");
    lv_obj_align(s_ms_sub, LV_ALIGN_TOP_MID, 0, 188);
    lv_obj_t *g = label(p, &s_f16, C_SUB,
                        "OK  左键（按住拖拽）\n" LV_SYMBOL_UP "  右键\n" LV_SYMBOL_DOWN "  按住滚动 · 单击暂停");
    lv_obj_align(g, LV_ALIGN_TOP_MID, 0, 218);
    s_ms_hint = label(p, &s_f16, C_DIM, "");
    lv_obj_align(s_ms_hint, LV_ALIGN_TOP_MID, 0, 284);
}

static void build_overlays(void)
{
    // 配对确认浮层
    s_bind_modal = box(s_scr, 200, 120, 16, C_CARD);
    lv_obj_set_style_border_width(s_bind_modal, 2, 0);
    lv_obj_set_style_border_color(s_bind_modal, lv_color_hex(C_AMBER), 0);
    lv_obj_align(s_bind_modal, LV_ALIGN_CENTER, 0, -10);
    lv_obj_t *t = label(s_bind_modal, &s_f24, C_AMBER, "配对请求");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 18);
    lv_obj_t *d = label(s_bind_modal, &s_f16, C_TEXT, "按 OK 确认配对");
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 66);
    lv_obj_set_hidden(s_bind_modal, true);

    // 休眠提示(全屏)
    s_sleep_layer = box(s_scr, 240, 320, 0, C_BG);
    lv_obj_t *moon = box(s_sleep_layer, 64, 64, LV_RADIUS_CIRCLE, C_BLUE);
    lv_obj_align(moon, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_t *cut = box(s_sleep_layer, 56, 56, LV_RADIUS_CIRCLE, C_BG);
    lv_obj_align_to(cut, moon, LV_ALIGN_CENTER, 14, -10);
    lv_obj_t *st = label(s_sleep_layer, &s_f24, C_TEXT, "即将休眠");
    lv_obj_align(st, LV_ALIGN_TOP_MID, 0, 160);
    s_sleep_reason = label(s_sleep_layer, &s_f16, C_SUB, "");
    lv_obj_align(s_sleep_reason, LV_ALIGN_TOP_MID, 0, 198);
    lv_obj_t *wk = label(s_sleep_layer, &s_f16, C_DIM, "按任意键唤醒");
    lv_obj_align(wk, LV_ALIGN_TOP_MID, 0, 250);
    lv_obj_set_hidden(s_sleep_layer, true);
}

// ---------------------------------------------------------------- 刷新

static void refresh_topbar(const mic_snapshot_t *s, bool usb)
{
    const char *link;
    uint32_t col;
    switch (s->link) {
    case MIC_LINK_CONNECTED:   link = "已连接";   col = C_BLUE; break;
    case MIC_LINK_CONNECTING:  link = "连接中";   col = C_SUB;  break;
    case MIC_LINK_ADVERTISING: link = "等待连接"; col = C_DIM;  break;
    default:                   link = "蓝牙关闭"; col = C_DIM;  break;
    }
    set_text(s_link_lbl, link);
    set_color(s_bt_icon, col);
    set_color(s_link_lbl, s->link == MIC_LINK_CONNECTED ? C_TEXT : C_SUB);

    char buf[16];
    if (s->battery_soc >= 0) snprintf(buf, sizeof(buf), "%d%%", s->battery_soc);
    else strlcpy(buf, "--", sizeof(buf));
    const char *cur = lv_label_get_text(s_bat_lbl);
    if (!cur || strcmp(cur, buf) != 0) {
        lv_label_set_text(s_bat_lbl, buf);
        lv_obj_update_layout(s_bat_lbl);
        // 电池图标贴在百分比左侧(只在文字宽度可能变化时重新排布)
        lv_obj_align_to(s_bat_nub, s_bat_lbl, LV_ALIGN_OUT_LEFT_MID, -4, 1);
        lv_obj_align_to(s_bat_body, s_bat_nub, LV_ALIGN_OUT_LEFT_MID, 0, 0);
        lv_obj_align_to(s_bat_usb, s_bat_body, LV_ALIGN_OUT_LEFT_MID, -4, 0);
    }
    set_hidden(s_bat_usb, !usb);
    int soc = s->battery_soc < 0 ? 0 : s->battery_soc;
    int w = 1 + soc * 15 / 100;
    if (lv_obj_get_width(s_bat_fill) != w) lv_obj_set_width(s_bat_fill, w);
    uint32_t bc = s->battery_soc < 0 ? C_DIM
                : s->battery_soc <= MIC_LOW_BATTERY_SOC ? C_RED
                : s->battery_soc <= 20 ? C_AMBER : C_GREEN;
    set_bg(s_bat_fill, bc);
    set_color(s_bat_lbl, s->battery_soc >= 0 && s->battery_soc <= MIC_LOW_BATTERY_SOC ? C_RED : C_TEXT);
}

static void refresh_mic(const mic_snapshot_t *s)
{
    char buf[48], dur[16];
    bool connected = s->link == MIC_LINK_CONNECTED;

    // 电平:快升慢落,外圈像音量表一样跳动
    int target = s->state == MIC_STATE_LIVE ? s->level : 0;
    s_level_shown = target > s_level_shown ? target : s_level_shown * 3 / 4;
    if (lv_arc_get_value(s_ring) != s_level_shown) lv_arc_set_value(s_ring, s_level_shown);

    switch (s->state) {
    case MIC_STATE_LIVE:
        set_bg(s_disk, C_RED);
        set_glyph_color(0xFFFFFF);
        set_arc_main(s_ring, C_RED_DARK);
        set_hidden(s_title, true);
        set_hidden(s_timer, false);
        fmt_duration(dur, sizeof(dur), s->live_seconds);
        set_text(s_timer, dur);
        set_text(s_sub, s->streaming ? "正在收音 · 已推送到 Mac"
                       : connected   ? "正在收音 · 等待 Mac 接收"
                                     : "正在收音 · 未连接");
        set_color(s_sub, s->streaming ? C_TEXT : C_AMBER);
        break;
    case MIC_STATE_PAUSED:
        set_bg(s_disk, C_AMBER_DK);
        set_glyph_color(C_AMBER);
        set_arc_main(s_ring, C_AMBER_DK);
        set_hidden(s_title, false);
        set_hidden(s_timer, true);
        set_text(s_title, "已暂停");
        set_color(s_title, C_AMBER);
        set_text(s_sub, "按 OK 结束收音");
        set_color(s_sub, C_SUB);
        break;
    default:
        set_bg(s_disk, C_CARD);
        set_glyph_color(connected ? C_TEXT : C_SUB);
        set_arc_main(s_ring, connected ? C_TRACK : C_CARD);
        set_hidden(s_title, false);
        set_hidden(s_timer, true);
        set_text(s_title, "麦克风已关闭");
        set_color(s_title, C_TEXT);
        set_text(s_sub, connected ? "按 OK 开始收音" : "在 Mac 上打开 AI Passport Mic");
        set_color(s_sub, C_SUB);
        break;
    }

    if (s->toast[0]) {
        set_text(s_hint, s->toast);
        set_color(s_hint, C_AMBER);
    } else if (s->state == MIC_STATE_OFF && esp_timer_get_time() / 4000000 % 2) {
        set_text(s_hint, "长按 " LV_SYMBOL_UP " 切换模式");      // 每 4 s 与按键说明交替
        set_color(s_hint, C_DIM);
    } else {
        snprintf(buf, sizeof(buf), "OK %s   " LV_SYMBOL_DOWN " 更多",
                 s->state == MIC_STATE_OFF ? "开麦" : "关麦");
        set_text(s_hint, buf);
        set_color(s_hint, C_DIM);
    }
}

static void refresh_info(const mic_snapshot_t *s, bool usb)
{
    char buf[40];
    set_text(s_info_val[0], s->link == MIC_LINK_CONNECTED   ? "已连接"
                          : s->link == MIC_LINK_CONNECTING  ? "连接中"
                          : s->link == MIC_LINK_ADVERTISING ? "等待连接" : "蓝牙关闭");
    if (s->link == MIC_LINK_CONNECTED) {
        snprintf(buf, sizeof(buf), "%s · MTU %u", s->session ? "已加密" : "未加密", (unsigned)s->mtu);
        set_text(s_info_val[1], buf);
        if (s->conn_itvl_x125) {
            snprintf(buf, sizeof(buf), "%d dBm · %u ms", (int)s->rssi,
                     (unsigned)(s->conn_itvl_x125 * 5 / 4));
        } else {
            snprintf(buf, sizeof(buf), "%d dBm", (int)s->rssi);
        }
        set_text(s_info_val[2], buf);
    } else {
        set_text(s_info_val[1], "-");
        set_text(s_info_val[2], "-");
    }
    if (s->battery_soc >= 0 && s->battery_mv > 0) {
        snprintf(buf, sizeof(buf), "%d%% · %d.%02d V", s->battery_soc, s->battery_mv / 1000,
                 s->battery_mv % 1000 / 10);
    } else if (s->battery_soc >= 0) {
        snprintf(buf, sizeof(buf), "%d%%", s->battery_soc);
    } else {
        strlcpy(buf, "不可用", sizeof(buf));
    }
    set_text(s_info_val[3], buf);
    set_text(s_info_val[4], usb ? "USB（不休眠）" : "电池");
    uint32_t m = s->total_live_s / 60;
    if (m >= 60) snprintf(buf, sizeof(buf), "%lu 小时 %lu 分", (unsigned long)(m / 60), (unsigned long)(m % 60));
    else snprintf(buf, sizeof(buf), "%lu 分 %lu 秒", (unsigned long)m, (unsigned long)(s->total_live_s % 60));
    set_text(s_info_val[5], buf);
    snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", s->mac[0], s->mac[1], s->mac[2],
             s->mac[3], s->mac[4], s->mac[5]);
    set_text(s_info_val[6], buf);
    set_text(s_info_val[7], "v" MIC_APP_VERSION);
}

static void refresh_power(void)
{
    mic_settings_t set;
    mic_power_out_t pw;
    bool usb;
    char buf[40];
    mic_app_settings_get(&set);
    mic_app_power_status(&pw, &usb);

    snprintf(buf, sizeof(buf), "%u 秒", (unsigned)set.screen_on_s);
    set_text(s_item_val[ITEM_SCREEN], buf);
    snprintf(buf, sizeof(buf), "%u 分钟", (unsigned)set.disc_sleep_min);
    set_text(s_item_val[ITEM_DISC], buf);
    if (set.idle_sleep_min) snprintf(buf, sizeof(buf), "%u 分钟", (unsigned)set.idle_sleep_min);
    else strlcpy(buf, "从不", sizeof(buf));
    set_text(s_item_val[ITEM_IDLE], buf);
    set_text(s_item_val[ITEM_SLEEP_NOW], LV_SYMBOL_RIGHT);
    set_text(s_item_val[ITEM_BACK], LV_SYMBOL_LEFT);

    for (int i = 0; i < ITEM_COUNT; i++) {
        bool sel = i == s_cursor;
        set_bg(s_items[i], sel ? C_CARD : C_BG);
        set_border(s_items[i], sel ? 2 : 0);
        set_color(s_item_val[i], sel ? C_BLUE : C_SUB);
    }

    if (usb) {
        strlcpy(buf, "USB 供电中，不会自动休眠", sizeof(buf));
    } else if (pw.sleep_in_s < 0) {
        strlcpy(buf, "收音中，不会自动休眠", sizeof(buf));
    } else if (pw.sleep_in_s >= 60) {
        snprintf(buf, sizeof(buf), "%ld 分钟后自动休眠", (long)((pw.sleep_in_s + 59) / 60));
    } else {
        snprintf(buf, sizeof(buf), "%ld 秒后自动休眠", (long)pw.sleep_in_s);
    }
    set_text(s_power_note, buf);
}

// 键盘 / 鼠标页底部:临时提示 > 没配对的引导 > 切换模式说明。
static void refresh_mode_hint(lv_obj_t *hint, const mic_snapshot_t *s, const input_snapshot_t *in)
{
    if (s->toast[0]) {
        set_text(hint, s->toast);
        set_color(hint, C_AMBER);
    } else if (!in->hid_attached) {
        set_text(hint, "请在 Mac 蓝牙设置中连接");
        set_color(hint, C_AMBER);
    } else {
        set_text(hint, "长按 " LV_SYMBOL_UP " 切换模式");
        set_color(hint, C_DIM);
    }
}

static void refresh_keys(const mic_snapshot_t *s, const input_snapshot_t *in)
{
    static const char *const G[KM_GESTURES] = { "单击", "双击", "长按" };
    for (int k = 0; k < KM_KEYS; k++) {
        char buf[128];
        size_t n = 0;
        bool hot = false;
        buf[0] = 0;
        for (int g = 0; g < KM_GESTURES; g++) {
            const km_action_t *a = &in->map.a[k][g];
            char act[24];
            if (km_reserved((km_key_t)k, (km_gesture_t)g)) strlcpy(act, "切换模式", sizeof(act));
            else if (a->type == KM_NONE) continue;
            else km_label(a, act, sizeof(act));
            if (in->flash[0] && strcmp(in->flash, act) == 0) hot = true;
            int w = snprintf(buf + n, sizeof(buf) - n, "%s%s  %s", n ? "\n" : "", G[g], act);
            if (w < 0 || (size_t)w >= sizeof(buf) - n) break;
            n += (size_t)w;
        }
        set_text(s_key_act[k], n ? buf : "未设置");
        set_color(s_key_act[k], hot ? C_GREEN : C_TEXT);
    }
    refresh_mode_hint(s_key_hint, s, in);
}

static void refresh_mouse(const mic_snapshot_t *s, const input_snapshot_t *in)
{
    const char *title, *sub, *icon = LV_SYMBOL_GPS;
    uint32_t col = C_CARD;
    if (in->scrolling) {
        title = "滚动中";
        sub = "上下点头或左右转动";
        icon = LV_SYMBOL_SHUFFLE;
        col = C_BLUE;
    } else if (in->mouse == AM_PAUSED) {
        title = "光标已暂停";
        sub = "单击 " LV_SYMBOL_DOWN " 恢复";
        icon = LV_SYMBOL_PAUSE;
        col = C_AMBER_DK;
    } else if (in->mouse == AM_CALIBRATING) {
        title = "正在校准";
        sub = "请放稳 1 秒";
        icon = LV_SYMBOL_REFRESH;
    } else if (in->mouse == AM_RESTING) {
        title = "鼠标模式";
        sub = "拿起即可移动光标";
    } else {
        title = "鼠标模式";
        sub = "转动设备移动光标";
        col = in->buttons ? C_GREEN : C_BLUE;
    }
    set_text(s_ms_title, title);
    set_text(s_ms_sub, sub);
    set_text(s_ms_icon, icon);
    set_bg(s_ms_disk, col);
    refresh_mode_hint(s_ms_hint, s, in);
}

static page_t home_page(void)
{
    switch (input_ctrl_mode()) {
    case INPUT_MODE_KEYS:  return PAGE_KEYS;
    case INPUT_MODE_MOUSE: return PAGE_MOUSE;
    default:               return PAGE_MIC;
    }
}

static void show_page(page_t p)
{
    for (int i = 0; i < PAGE_COUNT; i++) set_hidden(s_pages[i], i != (int)p);
    s_page = p;
    s_page_key_ms = esp_timer_get_time() / 1000;
    if (p == PAGE_POWER) s_cursor = 0;
}

static void ui_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_sleep_shown) return;
    mic_snapshot_t s;
    mic_core_snapshot(&s);
    mic_power_out_t pw;
    bool usb;
    mic_app_power_status(&pw, &usb);

    refresh_topbar(&s, usb);
    input_snapshot_t in;
    input_ctrl_snapshot(&in);
    const page_t home = home_page();
    const bool sub_page = s_page == PAGE_INFO || s_page == PAGE_POWER;
    if (s_page != home && (home != PAGE_MIC || !sub_page ||
                           esp_timer_get_time() / 1000 - s_page_key_ms > PAGE_RETURN_MS)) {
        show_page(home);
    }
    switch (s_page) {
    case PAGE_MIC: refresh_mic(&s); break;
    case PAGE_INFO: refresh_info(&s, usb); break;
    case PAGE_POWER: refresh_power(); break;
    case PAGE_KEYS: refresh_keys(&s, &in); break;
    case PAGE_MOUSE: refresh_mouse(&s, &in); break;
    default: break;
    }
    set_hidden(s_bind_modal, !s.bind_pending);
}

// ---------------------------------------------------------------- 对外接口

esp_err_t mic_ui_init(void)
{
    s_f16 = mic_font_16;
    s_f16.fallback = &lv_font_montserrat_14;
    s_f24 = mic_font_24;
    s_f24.fallback = &lv_font_montserrat_20;

    s_scr = lv_obj_create(NULL);
    lv_obj_remove_style_all(s_scr);
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(s_scr, false);

    for (int i = 0; i < PAGE_COUNT; i++) s_pages[i] = page_create();
    build_mic_page(s_pages[PAGE_MIC]);
    build_info_page(s_pages[PAGE_INFO]);
    build_power_page(s_pages[PAGE_POWER]);
    build_keys_page(s_pages[PAGE_KEYS]);
    build_mouse_page(s_pages[PAGE_MOUSE]);
    build_topbar();
    build_overlays();
    show_page(PAGE_MIC);
    ui_timer_cb(NULL);
    lv_screen_load(s_scr);
    lv_timer_create(ui_timer_cb, UI_PERIOD_MS, NULL);
    return ESP_OK;
}

static void power_item_activate(void)
{
    mic_settings_t set;
    mic_app_settings_get(&set);
    switch (s_cursor) {
    case ITEM_SCREEN: set.screen_on_s = mic_settings_next_screen_on(set.screen_on_s); break;
    case ITEM_DISC: set.disc_sleep_min = mic_settings_next_disc_sleep(set.disc_sleep_min); break;
    case ITEM_IDLE: set.idle_sleep_min = mic_settings_next_idle_sleep(set.idle_sleep_min); break;
    case ITEM_SLEEP_NOW: mic_app_request_sleep(); return;
    case ITEM_BACK: show_page(PAGE_MIC); return;
    default: return;
    }
    mic_app_settings_set(&set);
}

bool mic_ui_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (!bsp_lvgl_lock(500)) return false;
    bool consumed = false;
    bool refresh = false;
    if (s_sleep_shown) {
        consumed = true;
    } else if (mic_core_bind_pending()) {
        consumed = btn != BSP_BTN_OK;          // OK 交给核心确认配对
    } else if (ev == BSP_BTN_CLICK || ev == BSP_BTN_LONG) {
        s_page_key_ms = esp_timer_get_time() / 1000;
        refresh = true;
        switch (s_page) {
        case PAGE_MIC:
            if (btn == BSP_BTN_DOWN && ev == BSP_BTN_CLICK) show_page(PAGE_INFO);
            else if (btn == BSP_BTN_UP && ev == BSP_BTN_CLICK) show_page(PAGE_POWER);
            consumed = btn != BSP_BTN_OK;
            break;
        case PAGE_INFO:
            if (btn == BSP_BTN_DOWN && ev == BSP_BTN_CLICK) show_page(PAGE_POWER);
            else if (btn == BSP_BTN_UP && ev == BSP_BTN_CLICK) show_page(PAGE_MIC);
            consumed = btn != BSP_BTN_OK;
            break;
        case PAGE_POWER:
            consumed = true;
            if (ev == BSP_BTN_LONG) {
                show_page(PAGE_MIC);
            } else if (btn == BSP_BTN_DOWN) {
                s_cursor = (s_cursor + 1) % ITEM_COUNT;
            } else if (btn == BSP_BTN_UP) {
                if (s_cursor == 0) show_page(PAGE_INFO);
                else s_cursor--;
            } else if (btn == BSP_BTN_OK) {
                power_item_activate();
            }
            break;
        default:
            break;
        }
    } else {
        // PRESS / RELEASE / DOUBLE:只有 OK 的事件交给核心(核心只认 CLICK/LONG)。
        consumed = btn != BSP_BTN_OK;
    }
    if (refresh) ui_timer_cb(NULL);
    bsp_lvgl_unlock();
    return consumed;
}

void mic_ui_reset(void)
{
    if (!bsp_lvgl_lock(500)) return;
    if (s_page != home_page()) show_page(home_page());
    bsp_lvgl_unlock();
}

void mic_ui_show_sleep(mic_sleep_reason_t reason)
{
    if (!bsp_lvgl_lock(500)) return;
    const char *why;
    switch (reason) {
    case MIC_SLEEP_DISCONNECTED: why = "长时间未连接"; break;
    case MIC_SLEEP_IDLE:         why = "长时间未使用"; break;
    case MIC_SLEEP_LOW_BATTERY:  why = "电量过低，请充电"; break;
    case MIC_SLEEP_MANUAL:       why = "手动休眠"; break;
    default:                     why = ""; break;
    }
    set_text(s_sleep_reason, why);
    set_color(s_sleep_reason, reason == MIC_SLEEP_LOW_BATTERY ? C_RED : C_SUB);
    s_sleep_shown = reason != MIC_SLEEP_NONE;
    set_hidden(s_sleep_layer, !s_sleep_shown);
    if (s_sleep_shown) lv_obj_move_foreground(s_sleep_layer);
    bsp_lvgl_unlock();
}

bool mic_ui_on_home(void)
{
    return s_page == PAGE_MIC;
}
