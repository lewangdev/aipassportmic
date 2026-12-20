// components/bsp/src/bsp_display_power.c
// 息屏省电(可恢复):与 bsp_display_prepare_deep_sleep() 不同,这里不释放引脚,
// 随时可以亮屏。用于"屏幕关了但设备还在工作"(例如蓝牙待机)的场景。
#include "bsp_display.h"
#include "bsp_pins.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bsp_disp_pwr";

#define PAUSED_TIMERS_MAX 24

static bool s_panel_sleeping;
static bool s_lvgl_paused;
static bool s_pins_kept;
static lv_timer_t *s_paused[PAUSED_TIMERS_MAX];
static size_t s_paused_count;

// 自动浅睡眠期间 GPIO 默认切换到"睡眠配置"(浮空输入)。LCD 控制线与背光要保持
// 正常配置:浮空的 CS/SCLK 可能给面板打进噪声,浮空的背光栅极可能让背光半亮。
static void keep_pins_in_light_sleep(void) {
    if (s_pins_kept) return;
    const int pins[] = { BSP_LCD_BL, BSP_LCD_CS, BSP_LCD_SCLK, BSP_LCD_MOSI, BSP_LCD_DC };
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        if (pins[i] >= 0) (void)gpio_sleep_sel_dis((gpio_num_t)pins[i]);
    }
    s_pins_kept = true;
}

// 不能用 lv_timer_enable(false):那样 lv_timer_handler() 返回 1,esp_lvgl_port 的任务会
// 每个 tick 都醒来,CPU 永远进不了自动浅睡眠。改为停掉 tick 定时器并逐个暂停 LVGL
// 定时器,lv_timer_handler() 返回"无定时器就绪",任务每 task_max_sleep_ms 才醒一次。
static void lvgl_pause(void) {
    if (s_lvgl_paused) return;
    (void)lvgl_port_stop();
    lv_timer_enable(true);
    s_paused_count = 0;
    for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
        if (lv_timer_get_paused(t)) continue;
        if (s_paused_count == PAUSED_TIMERS_MAX) {
            ESP_LOGW(TAG, "LVGL 定时器过多,部分未暂停");
            break;
        }
        lv_timer_pause(t);
        s_paused[s_paused_count++] = t;
    }
    s_lvgl_paused = true;
}

static void lvgl_unpause(void) {
    if (!s_lvgl_paused) return;
    for (size_t i = 0; i < s_paused_count; i++) {
        // 暂停期间被删除的定时器不会再出现在链表里,只恢复仍然存在的。
        for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t)) {
            if (t == s_paused[i]) {
                lv_timer_resume(t);
                break;
            }
        }
    }
    s_paused_count = 0;
    (void)lvgl_port_resume();
    s_lvgl_paused = false;
    lv_display_t *disp = lv_display_get_default();
    if (disp) lv_obj_invalidate(lv_display_get_screen_active(disp));
}

esp_err_t bsp_display_set_sleep(bool sleep) {
    esp_lcd_panel_handle_t panel = bsp_display_panel();
    if (!panel) return ESP_ERR_INVALID_STATE;
    if (sleep == s_panel_sleeping && sleep == s_lvgl_paused) return ESP_OK;
    // 持 LVGL 锁:保证当前没有 flush 正在往面板发数据,也让暂停/恢复与渲染任务互斥。
    if (!bsp_lvgl_lock(1000)) return ESP_ERR_TIMEOUT;
    esp_err_t err = ESP_OK;
    if (sleep) {
        keep_pins_in_light_sleep();
        bsp_display_backlight(0);
        lvgl_pause();
        if (!s_panel_sleeping) {
            err = esp_lcd_panel_disp_on_off(panel, false);                   // 0x28 DISPOFF
            if (err == ESP_OK) err = esp_lcd_panel_disp_sleep(panel, true);  // 0x10 SLPIN
            if (err == ESP_OK) s_panel_sleeping = true;
        }
    } else {
        if (s_panel_sleeping) {
            err = esp_lcd_panel_disp_sleep(panel, false);                    // 0x11 SLPOUT
            // ST7789:SLPOUT 后至少 5 ms 才能发下一条命令。
            vTaskDelay(pdMS_TO_TICKS(10));
            if (err == ESP_OK) err = esp_lcd_panel_disp_on_off(panel, true); // 0x29 DISPON
            if (err == ESP_OK) s_panel_sleeping = false;
        }
        lvgl_unpause();     // 面板命令失败也要恢复 LVGL,避免界面永久冻结
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "%s失败: %s", sleep ? "息屏" : "亮屏", esp_err_to_name(err));
    bsp_lvgl_unlock();
    return err;
}

bool bsp_display_sleeping(void) {
    return s_panel_sleeping;
}
