// main/input_ctrl.c —— 麦克风 / 键盘 / 空中鼠标模式。见 input_ctrl.h。
#include "input_ctrl.h"

#include <stdio.h>
#include <string.h>

#include "bsp_motion.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hid_ble.h"
#include "mic_core.h"
#include "nvs.h"

static const char *TAG = "input";

#define NVS_NS             "mic_in"
#define TASK_STACK         4096
#define SAMPLE_MS          5       // 陀螺仪 ODR 224 Hz,5 ms 取一次
#define SLOW_SAMPLE_MS     40      // 静置 / 暂停时降频(仍能及时发现被拿起)
#define BUSY_POLL_MS       10
#define REPORT_MIN_GAP_MS  10      // 鼠标报告最小间隔(实际按连接间隔)
#define ACTIVITY_NOTE_MS   1000
#define FLASH_MS           1200
#define REP_QUEUE          16
#define IMU_PROBE_READS    40
#define IMU_PROBE_FRESH    3
#define SLEEP_WAIT_MS      500
#define IMU_STALE_MS       1000    // 超过此时间没有新数据:重启陀螺仪
#define IMU_RETRY_MS       2000    // 启动失败后的重试间隔

typedef enum { MSG_KEY = 0, MSG_APPLY, MSG_SLEEP } msg_kind_t;
typedef struct {
    uint8_t kind, btn, ev;
} msg_t;

typedef struct {
    uint8_t kind;   // 1 键盘,2 媒体
    uint8_t data[8];
} hid_rep_t;

static SemaphoreHandle_t s_mutex;
static SemaphoreHandle_t s_sleep_done;
static QueueHandle_t s_queue;
static input_change_cb_t s_on_change;

// 设置(s_mutex)
static volatile input_mode_t s_mode = INPUT_MODE_MIC;
static km_map_t s_map;
static int s_sens = AM_SENS_DEFAULT;
static uint32_t s_gen = 1;
static bool s_has_imu;

// 快照(s_mutex)
static am_state_t s_snap_mouse;
static bool s_snap_scroll;
static uint8_t s_snap_buttons;
static char s_flash[24];
static uint32_t s_flash_until;

// 以下只在输入任务里访问
static input_mode_t s_applied = INPUT_MODE_MIC;
static uint32_t s_applied_gen;
static km_engine_t s_km;
static am_t s_am;
static bool s_imu_on;
static uint32_t s_next_sample;
static uint32_t s_imu_ok_t;        // 最近一次读到有效数据(或刚启动)
static uint32_t s_imu_try_t;       // 最近一次尝试启动
static uint32_t s_last_send;
static uint32_t s_last_activity;
static uint8_t s_kb_codes[6], s_kb_mods[6];
static hid_rep_t s_rep[REP_QUEUE];
static int s_rep_head, s_rep_n;
// 鼠标模式按键
static bool s_up_down, s_up_long;
static uint32_t s_up_t;
static bool s_right_click;
static uint32_t s_down_t;

static uint32_t now32(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void lock(void) { xSemaphoreTake(s_mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mutex); }

const char *input_mode_name(input_mode_t mode)
{
    switch (mode) {
    case INPUT_MODE_KEYS:  return "键盘模式";
    case INPUT_MODE_MOUSE: return "鼠标模式";
    default:               return "麦克风模式";
    }
}

// ---------------------------------------------------------------- NVS

static void load(void)
{
    km_default(&s_map);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t v;
    if (nvs_get_u8(h, "mode", &v) == ESP_OK && v < INPUT_MODE_COUNT) s_mode = (input_mode_t)v;
    if (nvs_get_u8(h, "sens", &v) == ESP_OK && v >= AM_SENS_MIN && v <= AM_SENS_MAX) s_sens = v;
    uint8_t blob[KM_WIRE_SIZE];
    size_t n = sizeof(blob);
    if (nvs_get_blob(h, "keys", blob, &n) == ESP_OK) km_decode(&s_map, blob, n);
    nvs_close(h);
}

static void save(void)
{
    lock();
    uint8_t mode = (uint8_t)s_mode, sens = (uint8_t)s_sens;
    uint8_t blob[KM_WIRE_SIZE];
    km_encode(&s_map, blob);
    unlock();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "mode", mode);
    nvs_set_u8(h, "sens", sens);
    nvs_set_blob(h, "keys", blob, sizeof(blob));
    nvs_commit(h);
    nvs_close(h);
}

static void post(msg_kind_t kind, uint8_t btn, uint8_t ev)
{
    if (!s_queue) return;
    msg_t m = { (uint8_t)kind, btn, ev };
    if (xQueueSend(s_queue, &m, 0) != pdTRUE) ESP_LOGW(TAG, "输入队列满,丢弃 %d", kind);
}

static void bump(void)
{
    lock();
    s_gen++;
    unlock();
    post(MSG_APPLY, 0, 0);
}

// ---------------------------------------------------------------- 陀螺仪

static void imu_off(void)
{
    if (!s_imu_on) return;
    if (bsp_motion_deinit() != ESP_OK) ESP_LOGW(TAG, "陀螺仪关闭失败");
    s_imu_on = false;
}

static bool imu_on(void)
{
    if (s_imu_on) return true;
    s_imu_try_t = now32();
    esp_err_t err = bsp_motion_init(BSP_MOTION_ACCEL_GYRO);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "陀螺仪启动失败: %s", esp_err_to_name(err));
        bsp_motion_deinit();
        return false;
    }
    s_imu_on = true;
    s_next_sample = s_imu_ok_t = now32();
    return true;
}

static bool imu_probe(void)
{
    esp_err_t err = bsp_motion_init(BSP_MOTION_ACCEL_GYRO);
    if (err != ESP_OK) {
        if (err != ESP_ERR_NOT_FOUND) ESP_LOGW(TAG, "陀螺仪探测失败: %s", esp_err_to_name(err));
        bsp_motion_deinit();
        return false;
    }
    int fresh = 0;
    for (int i = 0; i < IMU_PROBE_READS && fresh < IMU_PROBE_FRESH; i++) {
        bsp_motion_sample_t s;
        if (bsp_motion_read(&s) == ESP_OK) fresh++;
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
    }
    bsp_motion_deinit();
    // init 已核对芯片 ID,足以确认是 Motion 版。传感器偶尔在上电后迟迟不出数据,
    // 不能因此整次开机禁用鼠标:进入鼠标模式后由 mouse_tick 重启恢复。
    ESP_LOGI(TAG, "陀螺仪已识别(%d 帧有效)", fresh);
    return true;
}

// ---------------------------------------------------------------- HID 报告

static void rep_push(const hid_rep_t *r)
{
    if (s_rep_n == REP_QUEUE) {                       // 满了丢最旧的(Mac 不在线时才会发生)
        s_rep_head = (s_rep_head + 1) % REP_QUEUE;
        s_rep_n--;
    }
    s_rep[(s_rep_head + s_rep_n) % REP_QUEUE] = *r;
    s_rep_n++;
}

static void rep_flush(void)
{
    while (s_rep_n) {
        if (!hid_ble_keyboard_ready()) {              // 没有 HID 主机:丢弃,别攒着以后乱发
            s_rep_n = 0;
            return;
        }
        const hid_rep_t *r = &s_rep[s_rep_head];
        esp_err_t err = r->kind == 1 ? hid_ble_keyboard(r->data[0], &r->data[2])
                                     : hid_ble_consumer((uint16_t)(r->data[0] | (r->data[1] << 8)));
        if (err == ESP_ERR_NO_MEM) return;            // 缓冲满,下一轮重试
        s_rep_head = (s_rep_head + 1) % REP_QUEUE;
        s_rep_n--;
    }
}

static void kb_update(uint8_t mods, uint8_t code, bool down)
{
    int idx = -1;
    for (int i = 0; i < 6; i++) {
        if (s_kb_codes[i] == code) idx = i;
    }
    if (down && idx < 0) {
        for (int i = 0; i < 6; i++) {
            if (!s_kb_codes[i]) {
                s_kb_codes[i] = code;
                s_kb_mods[i] = mods;
                break;
            }
        }
    } else if (!down && idx >= 0) {
        s_kb_codes[idx] = 0;
        s_kb_mods[idx] = 0;
    }
    hid_rep_t r = { .kind = 1 };
    for (int i = 0; i < 6; i++) r.data[0] |= s_kb_mods[i];
    memcpy(&r.data[2], s_kb_codes, 6);
    rep_push(&r);
}

static void flash(const km_action_t *a)
{
    char label[24];
    km_label(a, label, sizeof(label));
    lock();
    strlcpy(s_flash, label, sizeof(s_flash));
    s_flash_until = now32() + FLASH_MS;
    unlock();
}

static void note_activity(uint32_t t, bool force)
{
    if (!force && t - s_last_activity < ACTIVITY_NOTE_MS) return;
    s_last_activity = t;
    mic_core_note_activity();
}

static void sink_key(void *ctx, uint8_t mods, uint16_t code, bool down)
{
    (void)ctx;
    kb_update(mods, (uint8_t)code, down);
    if (down) {
        km_action_t a = { KM_KEYBOARD, mods, code };
        flash(&a);
    }
}

static void sink_consumer(void *ctx, uint16_t code, bool down)
{
    (void)ctx;
    hid_rep_t r = { .kind = 2, .data = { (uint8_t)(down ? code & 0xFF : 0), (uint8_t)(down ? code >> 8 : 0) } };
    rep_push(&r);
    if (down) {
        km_action_t a = { KM_CONSUMER, 0, code };
        flash(&a);
    }
}

static void sink_mic(void *ctx)
{
    (void)ctx;
    mic_core_toggle_mic();
}

static void sink_mode(void *ctx)
{
    (void)ctx;
    input_ctrl_cycle_mode();
}

static const km_sink_t SINK = { sink_key, sink_consumer, sink_mic, sink_mode };

// ---------------------------------------------------------------- 鼠标

static void mouse_send(uint32_t t, bool force)
{
    uint32_t gap = (uint32_t)sc_ble_conn_interval() * 5 / 4;
    if (gap < REPORT_MIN_GAP_MS) gap = REPORT_MIN_GAP_MS;
    if (!force && t - s_last_send < gap) return;
    am_report_t r;
    if (!am_take_report(&s_am, &r)) return;
    if (!hid_ble_mouse_ready()) {
        if (s_right_click) {
            s_right_click = false;
            am_set_buttons(&s_am, s_am.buttons & (uint8_t)~AM_BTN_RIGHT, t);
        }
        return;
    }
    esp_err_t err = hid_ble_mouse(r.buttons, r.dx, r.dy, r.wheel, r.pan);
    if (err == ESP_ERR_NO_MEM) {
        am_return_report(&s_am, &r);
        return;
    }
    s_last_send = t;
    if (r.dx || r.dy || r.wheel || r.pan) note_activity(t, false);
    if (s_right_click && (r.buttons & AM_BTN_RIGHT)) {
        s_right_click = false;                         // 右键按下已发出,下一帧抬起
        am_set_buttons(&s_am, s_am.buttons & (uint8_t)~AM_BTN_RIGHT, t);
    }
}

static void mouse_key(bsp_btn_t btn, bool down, uint32_t t)
{
    switch (btn) {
    case BSP_BTN_OK: {
        uint8_t b = down ? (s_am.buttons | AM_BTN_LEFT) : (s_am.buttons & (uint8_t)~AM_BTN_LEFT);
        am_set_buttons(&s_am, b, t);
        mouse_send(t, true);
        break;
    }
    case BSP_BTN_UP:
        if (down) {
            s_up_down = true;
            s_up_long = false;
            s_up_t = t;
            am_brace(&s_am, t);
        } else if (s_up_down) {
            s_up_down = false;
            if (!s_up_long) {
                am_set_buttons(&s_am, s_am.buttons | AM_BTN_RIGHT, t);
                s_right_click = true;
                mouse_send(t, true);
            }
        }
        break;
    case BSP_BTN_DOWN:
        if (down) {
            s_down_t = t;
            am_set_scroll(&s_am, true);
        } else {
            bool tap = am_scroll_travel(&s_am) < 0.5f && t - s_down_t < KM_HOLD_MS;
            am_set_scroll(&s_am, false);
            if (tap) am_set_paused(&s_am, !s_am.paused);
        }
        break;
    }
}

static void mouse_tick(uint32_t t)
{
    if (s_up_down && !s_up_long && t - s_up_t >= KM_HOLD_MS) {
        s_up_long = true;
        input_ctrl_cycle_mode();
    }
    if (s_imu_on && t - s_imu_ok_t > IMU_STALE_MS) {
        ESP_LOGW(TAG, "陀螺仪 %d ms 没有新数据,重启", IMU_STALE_MS);
        imu_off();
        imu_on();
        t = now32();
    } else if (!s_imu_on && t - s_imu_try_t > IMU_RETRY_MS) {
        imu_on();
        t = now32();
    }
    if (s_imu_on && (int32_t)(t - s_next_sample) >= 0) {
        am_state_t st = am_state(&s_am);
        bool slow = (st == AM_RESTING || st == AM_PAUSED) && !s_am.scrolling;
        s_next_sample = t + (slow ? SLOW_SAMPLE_MS : SAMPLE_MS);
        bsp_motion_sample_t s;
        esp_err_t err = bsp_motion_read(&s);
        if (err == ESP_OK) {
            s_imu_ok_t = t;
            am_sample(&s_am, s.accel, s.gyro, t);
        } else if (err != ESP_ERR_NOT_FINISHED) {
            static uint32_t last_log;
            if (t - last_log > 5000) {
                last_log = t;
                ESP_LOGW(TAG, "陀螺仪读取失败: %s", esp_err_to_name(err));
            }
        }
    }
    mouse_send(t, false);
}

static void mouse_release_all(uint32_t t)
{
    s_up_down = false;
    s_right_click = false;
    am_set_scroll(&s_am, false);
    if (s_am.buttons) {
        am_set_buttons(&s_am, 0, t);
        mouse_send(t, true);
    }
}

// ---------------------------------------------------------------- 模式切换

static void enter_mode(input_mode_t mode, uint32_t t)
{
    if (s_applied == INPUT_MODE_KEYS) {
        km_engine_reset(&s_km);
        rep_flush();
    } else if (s_applied == INPUT_MODE_MOUSE) {
        mouse_release_all(t);
        imu_off();
    }
    s_applied = mode;
    if (mode == INPUT_MODE_MOUSE) {
        // 保留已学到的零偏,省去重新校准;其余状态从头开始。
        float bias[3];
        bool valid = s_am.bias_valid;
        memcpy(bias, s_am.bias, sizeof(bias));
        lock();
        int sens = s_sens;
        unlock();
        am_init(&s_am, sens);
        if (valid) {
            memcpy(s_am.bias, bias, sizeof(bias));
            s_am.bias_valid = true;
        }
        if (!imu_on()) ESP_LOGE(TAG, "鼠标模式无法启动陀螺仪");
    }
    ESP_LOGI(TAG, "进入%s", input_mode_name(mode));
}

static void apply(void)
{
    lock();
    uint32_t gen = s_gen;
    input_mode_t mode = s_mode;
    km_map_t map = s_map;
    int sens = s_sens;
    unlock();
    if (gen == s_applied_gen) return;
    s_applied_gen = gen;
    uint32_t t = now32();
    km_engine_set_map(&s_km, &map);
    am_set_sensitivity(&s_am, sens);
    if (mode != s_applied) enter_mode(mode, t);
}

static TickType_t wait_ticks(uint32_t t)
{
    uint32_t w = 1000;
    if (s_applied == INPUT_MODE_MOUSE && s_imu_on) {
        int32_t d = (int32_t)(s_next_sample - t);
        w = d < 1 ? 1 : (uint32_t)d;
    }
    if ((s_applied == INPUT_MODE_KEYS && km_engine_busy(&s_km)) || s_rep_n || s_up_down || s_right_click) {
        if (w > BUSY_POLL_MS) w = BUSY_POLL_MS;
    }
    TickType_t ticks = pdMS_TO_TICKS(w);
    return ticks ? ticks : 1;
}

static void update_snapshot(void)
{
    am_state_t st = s_applied == INPUT_MODE_MOUSE ? am_state(&s_am) : AM_CALIBRATING;
    lock();
    s_snap_mouse = st;
    s_snap_scroll = s_applied == INPUT_MODE_MOUSE && s_am.scrolling;
    s_snap_buttons = s_applied == INPUT_MODE_MOUSE ? s_am.buttons : 0;
    unlock();
}

static void input_task(void *arg)
{
    (void)arg;
    for (;;) {
        msg_t m;
        bool got = xQueueReceive(s_queue, &m, wait_ticks(now32())) == pdTRUE;
        apply();
        uint32_t t = now32();
        if (got && m.kind == MSG_SLEEP) {
            enter_mode(INPUT_MODE_MIC, t);
            xSemaphoreGive(s_sleep_done);
            for (;;) vTaskDelay(portMAX_DELAY);       // 深睡前停住,不再碰 I2C
        }
        if (got && m.kind == MSG_KEY && (m.ev == BSP_BTN_PRESS || m.ev == BSP_BTN_RELEASE)) {
            bool down = m.ev == BSP_BTN_PRESS;
            if (down) note_activity(t, true);
            if (s_applied == INPUT_MODE_KEYS) {
                if (down) km_engine_press(&s_km, (km_key_t)m.btn, t);
                else km_engine_release(&s_km, (km_key_t)m.btn, t);
            } else if (s_applied == INPUT_MODE_MOUSE) {
                mouse_key((bsp_btn_t)m.btn, down, t);
            }
        }
        if (s_applied == INPUT_MODE_KEYS) km_engine_tick(&s_km, t);
        if (s_applied == INPUT_MODE_MOUSE) mouse_tick(t);
        rep_flush();
        update_snapshot();
    }
}

// ---------------------------------------------------------------- 对外接口

esp_err_t input_ctrl_init(input_change_cb_t on_change)
{
    s_on_change = on_change;
    s_mutex = xSemaphoreCreateMutex();
    s_sleep_done = xSemaphoreCreateBinary();
    s_queue = xQueueCreate(12, sizeof(msg_t));
    if (!s_mutex || !s_sleep_done || !s_queue) return ESP_ERR_NO_MEM;
    load();
    s_has_imu = imu_probe();
    if (s_mode == INPUT_MODE_MOUSE && !s_has_imu) s_mode = INPUT_MODE_MIC;
    km_engine_init(&s_km, &s_map, &SINK, NULL);
    am_init(&s_am, s_sens);
    s_applied_gen = 0;                                // 任务启动后 apply() 进入保存的模式
    ESP_LOGI(TAG, "启动:%s,灵敏度 %d", input_mode_name(s_mode), s_sens);
    if (xTaskCreate(input_task, "mic_hid", TASK_STACK, NULL, 6, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

input_mode_t input_ctrl_mode(void) { return s_mode; }
bool input_ctrl_has_imu(void) { return s_has_imu; }

bool input_ctrl_set_mode(input_mode_t mode)
{
    if (!s_mutex || mode >= INPUT_MODE_COUNT || (mode == INPUT_MODE_MOUSE && !s_has_imu)) return false;
    lock();
    bool changed = s_mode != mode;
    s_mode = mode;
    unlock();
    if (!changed) return true;
    bump();
    save();
    if (s_on_change) s_on_change(true);
    return true;
}

void input_ctrl_cycle_mode(void)
{
    input_mode_t m = (input_mode_t)((s_mode + 1) % INPUT_MODE_COUNT);
    if (m == INPUT_MODE_MOUSE && !s_has_imu) m = INPUT_MODE_MIC;
    input_ctrl_set_mode(m);
}

void input_ctrl_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (ev != BSP_BTN_PRESS && ev != BSP_BTN_RELEASE) return;
    post(MSG_KEY, (uint8_t)btn, (uint8_t)ev);
}

void input_ctrl_snapshot(input_snapshot_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_mutex) return;
    uint32_t t = now32();
    lock();
    out->mode = s_mode;
    out->has_imu = s_has_imu;
    out->sensitivity = s_sens;
    out->mouse = s_snap_mouse;
    out->scrolling = s_snap_scroll;
    out->buttons = s_snap_buttons;
    out->map = s_map;
    if ((int32_t)(s_flash_until - t) > 0) strlcpy(out->flash, s_flash, sizeof(out->flash));
    unlock();
    out->hid_encrypted = hid_ble_encrypted();
    out->hid_attached = hid_ble_host_attached();
}

sc_ble_link_mode_t input_ctrl_link_pref(void)
{
    switch (s_mode) {
    case INPUT_MODE_MOUSE: {
        lock();
        bool moving = s_snap_scroll || s_snap_mouse == AM_ACTIVE || s_snap_mouse == AM_CALIBRATING;
        unlock();
        return moving ? SC_BLE_LINK_MOUSE : SC_BLE_LINK_KEYS;
    }
    case INPUT_MODE_KEYS:
        return SC_BLE_LINK_KEYS;
    default:
        return SC_BLE_LINK_IDLE;
    }
}

size_t input_ctrl_state(uint8_t *out, size_t cap)
{
    if (cap < INPUT_STATE_SIZE || !s_mutex) return 0;
    lock();
    out[0] = INPUT_PROTO_VERSION;
    out[1] = INPUT_CAP_HID | (s_has_imu ? INPUT_CAP_IMU : 0);
    out[2] = (uint8_t)s_mode;
    out[3] = (uint8_t)s_sens;
    km_encode(&s_map, &out[5]);
    unlock();
    out[4] = (hid_ble_encrypted() ? INPUT_HID_ENCRYPTED : 0) | (hid_ble_host_attached() ? INPUT_HID_ATTACHED : 0);
    return INPUT_STATE_SIZE;
}

size_t input_ctrl_vendor(uint8_t id, const uint8_t *payload, size_t len, uint8_t *out, size_t cap, bool *ok)
{
    *ok = true;
    switch (id) {
    case INPUT_CMD_GET:
        break;
    case INPUT_CMD_SET_KEYMAP: {
        km_map_t m;
        if (!km_decode(&m, payload, len)) {
            *ok = false;
            break;
        }
        lock();
        s_map = m;
        unlock();
        bump();
        save();
        break;
    }
    case INPUT_CMD_RESET_KEYS:
        lock();
        km_default(&s_map);
        unlock();
        bump();
        save();
        break;
    case INPUT_CMD_SET_MODE:
        *ok = len >= 1 && input_ctrl_set_mode((input_mode_t)payload[0]);
        break;
    case INPUT_CMD_SET_MOUSE:
        if (len < 1 || payload[0] < AM_SENS_MIN || payload[0] > AM_SENS_MAX) {
            *ok = false;
            break;
        }
        lock();
        s_sens = payload[0];
        unlock();
        bump();
        save();
        break;
    case INPUT_CMD_PAIR:
        *ok = sc_ble_request_security() == ESP_OK;
        break;
    case INPUT_CMD_UNPAIR:
        *ok = sc_ble_forget_bonds() == ESP_OK;
        break;
    default:
        *ok = false;
        break;
    }
    return input_ctrl_state(out, cap);
}

void input_ctrl_factory_reset(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_all(h);
    nvs_commit(h);
    nvs_close(h);
}

void input_ctrl_prepare_sleep(void)
{
    if (!s_queue) return;
    xSemaphoreTake(s_sleep_done, 0);
    post(MSG_SLEEP, 0, 0);
    if (xSemaphoreTake(s_sleep_done, pdMS_TO_TICKS(SLEEP_WAIT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "等待输入任务进入休眠准备超时");
    }
}
