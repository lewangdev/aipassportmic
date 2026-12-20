// main/main.c —— AI Passport Mic 固件(配合 Mac 端 AI Passport Mic App 使用)。
//
// Mac 端 App(github.com/lewangdev/aipassportmic,源自 BeanMic)通过 BLE 接收安克 AI 录音豆
// D3200 的实时 Opus 流,送进 App 自带的虚拟麦克风。本固件让 AI Passport 以 D3200 的身份工作,
// App 不需要特殊适配就能把它当成 Mac 的无线麦克风(合盖也能用)。
//
// 按键:
//   OK   单击  开麦 / 关麦(息屏时也直接生效);配对请求时为确认配对
//   ▼ / ▲ 单击  麦克风页 → 设备状态 → 省电设置;设置页内为上下选择,OK 修改
//   OK   长按  设置页内:返回麦克风页
//   ▲   长按  切换模式:麦克风 → 键盘 → 空中鼠标(Motion 版)→ 麦克风
// 键盘 / 鼠标模式下三个键通过蓝牙 HID 直接控制 Mac,见 input_ctrl.h。
// 省电:操作后亮屏(默认 15 s)→ 暗屏 10 s → 息屏(面板休眠、LVGL 暂停、按键慢速巡检、
// CPU 自动浅睡眠、BLE 放宽连接参数);长时间未连接 / 空闲 → 深睡,任意键唤醒。
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "hid_ble.h"
#include "input_ctrl.h"
#include "key_guard.h"
#include "mic_app.h"
#include "mic_core.h"
#include "mic_policy.h"
#include "mic_ui.h"

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "main";

#define INPUT_QUEUE_DEPTH   8
#define BACKLIGHT_ON        100
#define BACKLIGHT_DIM       12
#define BACKLIGHT_NOTICE    40
#define KEY_GUARD_MAX_US    (10LL * 1000 * 1000)
#define POWER_PERIOD_ON_MS  200
#define POWER_PERIOD_OFF_MS 1000
#define SLEEP_NOTICE_MS     2000
#define SETTINGS_NS         "mic_set"

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t event;
} input_event_t;

static QueueHandle_t s_input_queue;
static volatile bool s_input_ready;
static key_guard_t s_key_guard;
static TaskHandle_t s_power_task;

static SemaphoreHandle_t s_state_mutex;
static mic_settings_t s_settings;
static mic_power_out_t s_power_out = { .screen = MIC_SCREEN_ON, .sleep_in_s = -1 };
static volatile bool s_usb;
static volatile bool s_sleep_requested;
static volatile mic_screen_t s_screen = MIC_SCREEN_ON;
static volatile int64_t s_last_key_ms;

// 按下时屏幕不是全亮:这一下只负责点亮,后续事件吞掉。例外:麦克风主页上的 OK 照常
// 开关麦(息屏盲按也能用)。休眠提示期间的按键只取消休眠,整次按动都吞掉。
static volatile bool s_swallow;
static volatile bool s_notice;
static volatile bsp_btn_t s_swallow_btn;
// 一次按动的全部事件都按"按下那一刻"的去向处理:中途切换模式不会让后半段误触发。
static bool s_route_hid;

static esp_pm_lock_handle_t s_pm_no_ls;    // 亮屏时禁止浅睡眠(背光 PWM、SPI 刷屏需要时钟)
static esp_pm_lock_handle_t s_pm_apb;      // 亮屏时保持 APB 80 MHz(LCD 像素时钟)
static bool s_pm_held;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

// ---------------------------------------------------------------- 设置(NVS)

static void settings_load(void)
{
    mic_settings_default(&s_settings);
    nvs_handle_t h;
    if (nvs_open(SETTINGS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v;
        if (nvs_get_u8(h, "screen", &v) == ESP_OK) s_settings.screen_on_s = v;
        if (nvs_get_u8(h, "disc", &v) == ESP_OK) s_settings.disc_sleep_min = v;
        if (nvs_get_u8(h, "idle", &v) == ESP_OK) s_settings.idle_sleep_min = v;
        nvs_close(h);
    }
    mic_settings_sanitize(&s_settings);
}

void mic_app_settings_get(mic_settings_t *out)
{
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    *out = s_settings;
    xSemaphoreGive(s_state_mutex);
}

void mic_app_settings_set(const mic_settings_t *in)
{
    mic_settings_t v = *in;
    mic_settings_sanitize(&v);
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_settings = v;
    xSemaphoreGive(s_state_mutex);
    nvs_handle_t h;
    if (nvs_open(SETTINGS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "screen", v.screen_on_s);
        nvs_set_u8(h, "disc", v.disc_sleep_min);
        nvs_set_u8(h, "idle", v.idle_sleep_min);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "省电设置:亮屏 %u s,未连接 %u min 休眠,空闲 %u min 休眠", v.screen_on_s,
             v.disc_sleep_min, v.idle_sleep_min);
}

void mic_app_power_status(mic_power_out_t *out, bool *usb_powered)
{
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    *out = s_power_out;
    xSemaphoreGive(s_state_mutex);
    *usb_powered = s_usb;
}

void mic_app_request_sleep(void)
{
    s_sleep_requested = true;
    if (s_power_task) xTaskNotifyGive(s_power_task);
}

// ---------------------------------------------------------------- 屏幕与电源

static void pm_hold(bool hold)
{
    if (hold == s_pm_held) return;
    s_pm_held = hold;
    if (s_pm_no_ls) hold ? esp_pm_lock_acquire(s_pm_no_ls) : esp_pm_lock_release(s_pm_no_ls);
    if (s_pm_apb) hold ? esp_pm_lock_acquire(s_pm_apb) : esp_pm_lock_release(s_pm_apb);
}

static void screen_apply(mic_screen_t target)
{
    mic_screen_t cur = s_screen;
    if (target == cur) {
        // 息屏中按键巡检可能被一次无效按动唤起过:重新进入慢速巡检。
        // 鼠标模式除外:点击要即时响应,保持全速轮询。
        if (cur == MIC_SCREEN_OFF) {
            const bool mouse = input_ctrl_mode() == INPUT_MODE_MOUSE;
            if (mouse && bsp_button_idle_poll_active()) (void)bsp_button_set_idle_poll(false);
            else if (!mouse && !bsp_button_idle_poll_active() && now_ms() - s_last_key_ms > 1000) {
                (void)bsp_button_set_idle_poll(true);
            }
        }
        return;
    }
    if (target == MIC_SCREEN_OFF) {
        bsp_display_backlight(0);
        mic_ui_reset();
        if (bsp_display_set_sleep(true) != ESP_OK) ESP_LOGW(TAG, "面板休眠失败");
        pm_hold(false);
        if (input_ctrl_mode() != INPUT_MODE_MOUSE) (void)bsp_button_set_idle_poll(true);
        s_screen = MIC_SCREEN_OFF;
        ESP_LOGI(TAG, "息屏,空闲堆 %u B", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        return;
    }
    if (cur == MIC_SCREEN_OFF) {
        pm_hold(true);
        (void)bsp_button_set_idle_poll(false);
        (void)bsp_display_set_sleep(false);
        vTaskDelay(pdMS_TO_TICKS(40));       // 等一帧画完再开背光,避免闪出旧画面
    }
    bsp_display_backlight(target == MIC_SCREEN_ON ? BACKLIGHT_ON : BACKLIGHT_DIM);
    s_screen = target;
}

static void log_warn(const char *step, esp_err_t err)
{
    if (err != ESP_OK) ESP_LOGW(TAG, "深睡继续:%s 失败: %s", step, esp_err_to_name(err));
}

// 返回 false 表示被用户按键取消。
static bool enter_deep_sleep(mic_sleep_reason_t reason)
{
    static const char *WHY[] = { "", "长时间未连接", "连接空闲", "电量耗尽", "手动" };
    ESP_LOGW(TAG, "准备深睡:%s", WHY[reason]);

    // 1. 提示 2 秒;期间按任意键取消(电量耗尽除外)。
    if (s_screen == MIC_SCREEN_OFF) {
        pm_hold(true);
        (void)bsp_button_set_idle_poll(false);
        (void)bsp_display_set_sleep(false);
    }
    mic_ui_show_sleep(reason);
    vTaskDelay(pdMS_TO_TICKS(40));
    bsp_display_backlight(BACKLIGHT_NOTICE);
    s_screen = MIC_SCREEN_DIM;
    int64_t key_before = s_last_key_ms;
    s_notice = true;
    for (int i = 0; i < SLEEP_NOTICE_MS / 50; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (reason != MIC_SLEEP_LOW_BATTERY && s_last_key_ms != key_before) {
            ESP_LOGI(TAG, "用户按键,取消深睡");
            s_notice = false;
            mic_ui_show_sleep(MIC_SLEEP_NONE);
            mic_core_note_user();
            return false;
        }
    }
    s_notice = false;

    // 2. 结束收音、通知 Mac、关闭 BLE。
    s_input_ready = false;
    input_ctrl_prepare_sleep();          // 先抬起键鼠按键、关陀螺仪,再断开 BLE
    mic_core_prepare_sleep();

    // 3. 三键共用的 GPIO0 是唤醒脚:按住时低电平唤醒条件立刻成立,等松手(最多 5 s)。
    for (int i = 0; i < 100; i++) {
        int mv = bsp_button_read_mv();
        if (mv >= BSP_BTN_MV_RELEASED_MIN) break;      // 读失败(mv < 0)不算松手,继续等
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    int level = 0;
    if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) {
        ESP_LOGE(TAG, "按键交回失败,重启");
        esp_restart();
    }
    log_warn("GPIO 唤醒", esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO, ESP_GPIO_WAKEUP_GPIO_LOW));

    // 4. 外设进入最低功耗:CW2017 → ES8311 → I2S → I2C → LCD(与 BSP 低功耗约定一致)。
    log_warn("CW2017", bsp_battery_sleep());
    log_warn("ES8311", bsp_audio_sleep());
    log_warn("I2S", bsp_audio_prepare_deep_sleep());
    log_warn("I2C", bsp_i2c_prepare_deep_sleep());
    if (!bsp_lvgl_lock(1000)) esp_restart();
    log_warn("LCD", bsp_display_prepare_deep_sleep());
    esp_deep_sleep_start();
    esp_restart();
    return true;
}

static void power_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t period = s_screen == MIC_SCREEN_OFF ? POWER_PERIOD_OFF_MS : POWER_PERIOD_ON_MS;
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(period));

        mic_snapshot_t snap;
        mic_core_snapshot(&snap);
        s_usb = usb_serial_jtag_is_connected();

        mic_settings_t set;
        mic_app_settings_get(&set);
        mic_power_in_t in = {
            .now_ms = now_ms(),
            .last_wake_ms = snap.last_wake_ms,
            .last_active_ms = snap.last_active_ms,
            .link_change_ms = snap.link_change_ms,
            .connected = snap.link == MIC_LINK_CONNECTED || hid_ble_host_attached(),
            .recording = snap.state != MIC_STATE_OFF,
            .usb_powered = s_usb,
            .hold_awake = snap.bind_pending,
            .battery_soc = snap.battery_soc,
        };
        mic_power_out_t out;
        mic_policy_eval(&set, &in, &out);
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_power_out = out;
        xSemaphoreGive(s_state_mutex);

        mic_sleep_reason_t reason = out.sleep;
        if (s_sleep_requested) {
            s_sleep_requested = false;
            reason = MIC_SLEEP_MANUAL;
        }
        if (reason != MIC_SLEEP_NONE) {
            if (!enter_deep_sleep(reason)) continue;
        }
        screen_apply(out.screen);
    }
}

// ---------------------------------------------------------------- 输入

static void process_input(const input_event_t *in)
{
    if (in->event == BSP_BTN_PRESS) {
        const bool home_ok = in->btn == BSP_BTN_OK && mic_ui_on_home();
        s_swallow = s_notice || (s_screen != MIC_SCREEN_ON && !home_ok);
        s_swallow_btn = in->btn;
        s_route_hid = !s_notice && !mic_core_bind_pending() && input_ctrl_mode() != INPUT_MODE_MIC;
    }
    s_last_key_ms = now_ms();
    mic_core_note_user();
    if (s_screen != MIC_SCREEN_ON && s_power_task) xTaskNotifyGive(s_power_task);   // 立即亮屏
    if (s_route_hid) {                   // 键鼠模式:息屏时按键也直接生效
        input_ctrl_key(in->btn, in->event);
        return;
    }
    if (in->btn == BSP_BTN_UP && in->event == BSP_BTN_LONG && !s_notice && !mic_core_bind_pending()) {
        input_ctrl_cycle_mode();
        return;
    }
    if (s_swallow && in->btn == s_swallow_btn) return;
    if (mic_ui_key(in->btn, in->event)) return;
    if (in->btn == BSP_BTN_OK && (in->event == BSP_BTN_CLICK || in->event == BSP_BTN_LONG)) {
        mic_core_key(in->btn, in->event);
    }
}

static void input_task(void *arg)
{
    (void)arg;
    input_event_t in;
    for (;;) {
        if (xQueueReceive(s_input_queue, &in, portMAX_DELAY) == pdTRUE) process_input(&in);
    }
}

// 按键回调运行在 button 组件的共享 esp_timer 任务:只入队,立即返回。
// 守卫必须先于就绪检查消费事件(见 key_guard.h)。
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) return;
    if (!s_input_ready || !s_input_queue) return;
    const input_event_t in = { .btn = btn, .event = ev };
    (void)xQueueSend(s_input_queue, &in, 0);
}

// ---------------------------------------------------------------- 启动

static void power_management_init(void)
{
    // 动态调频 + 自动浅睡眠:没有任何 PM 锁时(息屏且不在收音),CPU 在 BLE 事件之间
    // 浅睡眠。收音时 sc_audio 持 CPU 最高频锁;亮屏时这里持锁(背光 PWM 与 SPI 刷屏)。
    esp_pm_config_t pm = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = 40,
        .light_sleep_enable = true,
    };
    esp_err_t err = esp_pm_configure(&pm);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "电源管理不可用: %s(功能不受影响,只是更耗电)", esp_err_to_name(err));
        return;
    }
    if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "screen_ls", &s_pm_no_ls) != ESP_OK) s_pm_no_ls = NULL;
    if (esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "screen_apb", &s_pm_apb) != ESP_OK) s_pm_apb = NULL;
    pm_hold(true);      // 开机亮屏
}

void app_main(void)
{
    ESP_LOGI(TAG, "AI Passport 无线麦克风 v%s 启动", MIC_APP_VERSION);
    const uint32_t causes = esp_sleep_get_wakeup_causes();
    if (causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        // 按键唤醒:那颗键在启动期间还按着,先挡住它的动作直到松手。
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "按键唤醒");
    }

    s_state_mutex = xSemaphoreCreateMutex();
    // BLE/PHY 校准与本应用设置都在 NVS;失败时不擦除用户数据。
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) ESP_LOGE(TAG, "NVS 初始化失败: %s(未自动擦除)", esp_err_to_name(err));
    settings_load();
    power_management_init();

    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败(MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    if (bsp_battery_init() != ESP_OK) ESP_LOGW(TAG, "电量计不可用");

    if (input_ctrl_init(mic_core_input_changed) != ESP_OK) ESP_LOGE(TAG, "键鼠模式不可用");

    ESP_LOGI(TAG, "启动 BLE 前空闲堆 %u B", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (mic_core_start() != ESP_OK) {
        ESP_LOGE(TAG, "核心任务启动失败");
        return;
    }
    if (bsp_lvgl_lock(1000)) {
        mic_ui_init();
        bsp_lvgl_unlock();
    }
    bsp_display_backlight(BACKLIGHT_ON);

    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(input_event_t));
    if (s_input_queue && xTaskCreate(input_task, "mic_input", 4096, NULL, 5, NULL) == pdPASS) {
        if (bsp_button_init(on_key, NULL) == ESP_OK) {
            if (s_key_guard.armed) {
                key_guard_sync_released(&s_key_guard, bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN);
            }
            s_input_ready = true;
        } else {
            ESP_LOGE(TAG, "按键初始化失败");
        }
    }
    xTaskCreate(power_task, "mic_power", 4096, NULL, 4, &s_power_task);

    ESP_LOGI(TAG, "就绪,空闲堆 %u B(最大块 %u B)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}
