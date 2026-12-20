// main/keymap.c —— 键位表与手势识别。见 keymap.h。
#include "keymap.h"

#include <stdio.h>
#include <string.h>

static const km_action_t ACT_NONE = { KM_NONE, 0, 0 };

static km_action_t kb(uint8_t mods, uint16_t code)
{
    km_action_t a = { KM_KEYBOARD, mods, code };
    return a;
}

void km_default(km_map_t *m)
{
    memset(m, 0, sizeof(*m));
    // ▲ / ▼:方向键;▼ 长按 = 退格(按住连删,适合改语音输入的错字)
    m->a[KM_KEY_UP][KM_G_CLICK] = kb(0, 0x52);
    m->a[KM_KEY_DOWN][KM_G_CLICK] = kb(0, 0x51);
    m->a[KM_KEY_DOWN][KM_G_HOLD] = kb(0, 0x2A);
    // OK:回车;双击 = Esc;长按 = 开关麦
    m->a[KM_KEY_OK][KM_G_CLICK] = kb(0, 0x28);
    m->a[KM_KEY_OK][KM_G_DOUBLE] = kb(0, 0x29);
    m->a[KM_KEY_OK][KM_G_HOLD].type = KM_MIC;
}

bool km_reserved(km_key_t key, km_gesture_t g)
{
    return key == KM_KEY_UP && g == KM_G_HOLD;
}

static bool valid(const km_action_t *a)
{
    switch (a->type) {
    case KM_NONE: return true;
    case KM_KEYBOARD: return a->code >= 0x04 && a->code <= 0xA4 && (a->mods & 0xF0) == 0;
    case KM_CONSUMER: return a->code > 0 && a->code <= 0x03FF;
    case KM_MIC: return true;
    default: return false;
    }
}

void km_sanitize(km_map_t *m)
{
    for (int k = 0; k < KM_KEYS; k++) {
        for (int g = 0; g < KM_GESTURES; g++) {
            km_action_t *a = &m->a[k][g];
            if (km_reserved((km_key_t)k, (km_gesture_t)g) || !valid(a)) *a = ACT_NONE;
            if (a->type == KM_MIC || a->type == KM_NONE) a->mods = 0, a->code = 0;
            if (a->type == KM_CONSUMER) a->mods = 0;
        }
    }
}

void km_encode(const km_map_t *m, uint8_t out[KM_WIRE_SIZE])
{
    size_t o = 0;
    for (int k = 0; k < KM_KEYS; k++) {
        for (int g = 0; g < KM_GESTURES; g++) {
            const km_action_t *a = &m->a[k][g];
            out[o++] = a->type;
            out[o++] = a->mods;
            out[o++] = (uint8_t)(a->code & 0xFF);
            out[o++] = (uint8_t)(a->code >> 8);
        }
    }
}

bool km_decode(km_map_t *m, const uint8_t *in, size_t len)
{
    if (len < KM_WIRE_SIZE) return false;
    size_t o = 0;
    for (int k = 0; k < KM_KEYS; k++) {
        for (int g = 0; g < KM_GESTURES; g++) {
            km_action_t *a = &m->a[k][g];
            a->type = in[o];
            a->mods = in[o + 1];
            a->code = (uint16_t)(in[o + 2] | (in[o + 3] << 8));
            o += 4;
        }
    }
    km_sanitize(m);
    return true;
}

// ---------------------------------------------------------------- 名称

static const char *key_name(uint16_t code, char *tmp, size_t cap)
{
    if (code >= 0x04 && code <= 0x1D) {
        snprintf(tmp, cap, "%c", 'A' + (code - 0x04));
        return tmp;
    }
    if (code >= 0x1E && code <= 0x27) {
        snprintf(tmp, cap, "%c", code == 0x27 ? '0' : '1' + (code - 0x1E));
        return tmp;
    }
    if (code >= 0x3A && code <= 0x45) {
        snprintf(tmp, cap, "F%d", code - 0x3A + 1);
        return tmp;
    }
    switch (code) {
    case 0x28: return "Enter";
    case 0x29: return "Esc";
    case 0x2A: return "Backspace";
    case 0x2B: return "Tab";
    case 0x2C: return "Space";
    case 0x2D: return "-";
    case 0x2E: return "=";
    case 0x2F: return "[";
    case 0x30: return "]";
    case 0x31: return "\\";
    case 0x33: return ";";
    case 0x34: return "'";
    case 0x35: return "`";
    case 0x36: return ",";
    case 0x37: return ".";
    case 0x38: return "/";
    case 0x39: return "CapsLock";
    case 0x4A: return "Home";
    case 0x4B: return "PgUp";
    case 0x4C: return "Delete";
    case 0x4D: return "End";
    case 0x4E: return "PgDn";
    case 0x4F: return "Right";
    case 0x50: return "Left";
    case 0x51: return "Down";
    case 0x52: return "Up";
    default:
        snprintf(tmp, cap, "0x%02X", code);
        return tmp;
    }
}

static const char *consumer_name(uint16_t code)
{
    switch (code) {
    case 0xCD: return "Play/Pause";
    case 0xB5: return "Next";
    case 0xB6: return "Prev";
    case 0xE9: return "Vol+";
    case 0xEA: return "Vol-";
    case 0xE2: return "Mute";
    case 0x6F: return "Bright+";
    case 0x70: return "Bright-";
    default: return "Media";
    }
}

void km_label(const km_action_t *a, char *out, size_t cap)
{
    char tmp[8];
    switch (a->type) {
    case KM_KEYBOARD:
        snprintf(out, cap, "%s%s%s%s%s", (a->mods & KM_MOD_CTRL) ? "Ctrl+" : "",
                 (a->mods & KM_MOD_ALT) ? "Opt+" : "", (a->mods & KM_MOD_SHIFT) ? "Shift+" : "",
                 (a->mods & KM_MOD_GUI) ? "Cmd+" : "", key_name(a->code, tmp, sizeof(tmp)));
        break;
    case KM_CONSUMER:
        snprintf(out, cap, "%s", consumer_name(a->code));
        break;
    case KM_MIC:
        snprintf(out, cap, "%s", "开关麦");
        break;
    default:
        snprintf(out, cap, "-");
        break;
    }
}

// ---------------------------------------------------------------- 手势识别

static const km_action_t *act(const km_engine_t *e, km_key_t k, km_gesture_t g)
{
    return &e->map.a[k][g];
}

static bool mapped(const km_engine_t *e, km_key_t k, km_gesture_t g)
{
    return km_reserved(k, g) || act(e, k, g)->type != KM_NONE;
}

static void fire(km_engine_t *e, km_key_t k, km_gesture_t g, bool down)
{
    if (km_reserved(k, g)) {
        if (down && e->sink.mode) e->sink.mode(e->ctx);
        return;
    }
    const km_action_t *a = act(e, k, g);
    switch (a->type) {
    case KM_KEYBOARD:
        if (e->sink.key) e->sink.key(e->ctx, a->mods, a->code, down);
        break;
    case KM_CONSUMER:
        if (e->sink.consumer) e->sink.consumer(e->ctx, a->code, down);
        break;
    case KM_MIC:
        if (down && e->sink.mic) e->sink.mic(e->ctx);
        break;
    default:
        break;
    }
}

static void tap(km_engine_t *e, km_key_t k, km_gesture_t g)
{
    fire(e, k, g, true);
    fire(e, k, g, false);
}

static void flush_pending(km_engine_t *e, km_key_t except)
{
    for (int k = 0; k < KM_KEYS; k++) {
        if (k == (int)except || !e->k[k].pending_click) continue;
        e->k[k].pending_click = false;
        tap(e, (km_key_t)k, KM_G_CLICK);
    }
}

void km_engine_init(km_engine_t *e, const km_map_t *map, const km_sink_t *sink, void *ctx)
{
    memset(e, 0, sizeof(*e));
    e->map = *map;
    km_sanitize(&e->map);
    e->sink = *sink;
    e->ctx = ctx;
}

void km_engine_set_map(km_engine_t *e, const km_map_t *map)
{
    km_engine_reset(e);
    e->map = *map;
    km_sanitize(&e->map);
}

void km_engine_press(km_engine_t *e, km_key_t key, uint32_t now_ms)
{
    if ((unsigned)key >= KM_KEYS) return;
    km_keystate_t *s = &e->k[key];
    if (s->down) return;                     // 重复的按下事件
    flush_pending(e, key);                   // 换了一个键:别的键待定的单击立即生效
    s->down = true;
    s->t_down = now_ms;
    s->hold_fired = false;
    s->second = s->pending_click && now_ms - s->t_release <= KM_DOUBLE_GAP_MS;
    s->pending_click = false;
    s->passthrough = !mapped(e, key, KM_G_DOUBLE) && !mapped(e, key, KM_G_HOLD);
    if (s->passthrough) fire(e, key, KM_G_CLICK, true);
}

void km_engine_release(km_engine_t *e, km_key_t key, uint32_t now_ms)
{
    if ((unsigned)key >= KM_KEYS) return;
    km_keystate_t *s = &e->k[key];
    if (!s->down) return;
    km_engine_tick(e, now_ms);               // 先补判长按(事件可能比 tick 先到)
    s->down = false;
    if (s->passthrough) {
        fire(e, key, KM_G_CLICK, false);
    } else if (s->hold_fired) {
        fire(e, key, KM_G_HOLD, false);
    } else if (s->second) {
        tap(e, key, KM_G_DOUBLE);
    } else if (mapped(e, key, KM_G_DOUBLE)) {
        s->pending_click = true;
        s->t_release = now_ms;
    } else {
        tap(e, key, KM_G_CLICK);
    }
    s->second = false;
}

void km_engine_tick(km_engine_t *e, uint32_t now_ms)
{
    for (int k = 0; k < KM_KEYS; k++) {
        km_keystate_t *s = &e->k[k];
        if (s->down && !s->passthrough && !s->hold_fired && now_ms - s->t_down >= KM_HOLD_MS) {
            s->hold_fired = true;
            // 双击的第二下按住不放:按长按处理(没映射长按就什么都不做)
            if (mapped(e, (km_key_t)k, KM_G_HOLD)) fire(e, (km_key_t)k, KM_G_HOLD, true);
        }
        if (s->pending_click && now_ms - s->t_release > KM_DOUBLE_GAP_MS) {
            s->pending_click = false;
            tap(e, (km_key_t)k, KM_G_CLICK);
        }
    }
}

bool km_engine_busy(const km_engine_t *e)
{
    for (int k = 0; k < KM_KEYS; k++) {
        const km_keystate_t *s = &e->k[k];
        if (s->pending_click || (s->down && !s->passthrough && !s->hold_fired)) return true;
    }
    return false;
}

void km_engine_reset(km_engine_t *e)
{
    for (int k = 0; k < KM_KEYS; k++) {
        km_keystate_t *s = &e->k[k];
        if (s->down) {
            if (s->passthrough) fire(e, (km_key_t)k, KM_G_CLICK, false);
            else if (s->hold_fired && !km_reserved((km_key_t)k, KM_G_HOLD)) fire(e, (km_key_t)k, KM_G_HOLD, false);
        }
        memset(s, 0, sizeof(*s));
    }
}
