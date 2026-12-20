// main/mic_core.c —— 无线麦克风核心(由 soundcore Work 模拟器精简而来)。
//
// 任务划分:
//   mic_core —— 事件队列:BLE 命令、连接事件、按键、250 ms 节拍。所有状态修改都在这里。
//   mic_xfer —— BLE 推流:从内存环形缓冲取帧、加密、分片通知;实时作业跟随收音。
//   sc_audio —— 采集编码,帧回调直接追加到内存存储(持锁,极短)。
#include "mic_core.h"
#include "hid_ble.h"
#include "input_ctrl.h"

#include "bsp_battery.h"
#include "mic_store.h"
#include "sc_audio.h"
#include "sc_ble.h"
#include "sc_crypto.h"
#include "sc_xfer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "mic_core";

#define NVS_NS               "mic_dev"
#define EV_DATA_MAX          256
#define TICK_MS              250
#define BATTERY_POLL_MS      10000
#define FIRST_FILE_ID        1735689600u   // 2025-01-01:未同步时钟时 id 从这里递增
#define XFER_BLE_UNITS       6             // 每个通知帧的单元数(约 1 KB,按 MTU 拆包)
#define BIND_CONFIRM_MS      60000         // 配对请求后等用户按 OK 的时间
#define ORPHAN_STOP_MS       60000         // 收音中却没有 Mac 在接收:超过即自动关麦
#define FAST_LINK_HOLD_MS    5000          // 推流结束后保持快速连接参数的时间
#define CONNECT_FAST_MS      8000          // 刚连接时保持快速连接参数(握手、读信息)
#define ADV_FAST_MS          60000         // 断开/开机/按键后快速广播的时长
#define TOAST_MS             2500
#define MOUSE_LINK_HOLD_MS   10000         // 光标停下后保持鼠标连接参数的时间(避免来回协商)

typedef enum {
    EV_BLE_RX,
    EV_BLE_CONNECT,
    EV_BLE_DISCONNECT,
    EV_BLE_SUBSCRIBE,
    EV_KEY,
    EV_INPUT,
    EV_SLEEP,
} ev_type_t;

typedef struct {
    ev_type_t type;
    uint16_t len;
    uint8_t a, b;
    uint8_t data[EV_DATA_MAX];
} ev_t;

typedef struct {
    uint32_t gen;
    bool active;
    uint32_t file_id;
    uint32_t start_seq;
    bool realtime;
} job_t;

// ---- 状态(s_mutex 保护跨任务读取的部分)----
static SemaphoreHandle_t s_mutex;
static SemaphoreHandle_t s_sleep_done;
static QueueHandle_t s_queue;
static TaskHandle_t s_xfer_task;
static sc_rx_t s_rx;
static mic_store_t s_store;

static bool s_bound;
static uint32_t s_last_id;
static bool s_time_synced;
static sc_session_t s_session;
static uint8_t s_rec_status = SC_REC_STOPPED;
static uint32_t s_rec_file;
static bool s_connected;
static bool s_subscribed;
static mic_link_t s_link = MIC_LINK_OFF;
static int s_battery_soc = -1;
static int s_battery_mv = -1;
static uint8_t s_battery_bucket = 0xFF;
static uint8_t s_mac[6];
static char s_serial[17];
static char s_toast[48];
static int64_t s_toast_until;
static int64_t s_reset_at;
static int8_t s_rssi;

static int64_t s_last_active_ms;
static int64_t s_last_wake_ms;
static int64_t s_link_change_ms;
static int64_t s_connected_at;
static int64_t s_fast_until;
static int64_t s_orphan_since;
static uint32_t s_total_live_s;

static job_t s_job;
static volatile bool s_xfer_busy;
static volatile bool s_xfer_realtime;
static volatile uint32_t s_xfer_file, s_xfer_sent;

static int64_t s_bind_deadline;          // 0 = 没有待确认的配对请求(仅 core 任务访问)
static volatile bool s_bind_pending;

static void lock(void) { xSemaphoreTakeRecursive(s_mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGiveRecursive(s_mutex); }
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void wake_screen(void)
{
    int64_t t = now_ms();
    lock();
    s_last_wake_ms = t;
    s_last_active_ms = t;
    unlock();
}

static void toast_for(const char *msg, int64_t ms)
{
    int64_t t = now_ms();
    lock();
    strlcpy(s_toast, msg, sizeof(s_toast));
    s_toast_until = t + ms;
    s_last_wake_ms = t;
    unlock();
}

static void toast(const char *msg)
{
    toast_for(msg, TOAST_MS);
}

// ---------------------------------------------------------------- 持久化

static void nvs_save_u32(const char *key, uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, key, v);
    nvs_commit(h);
    nvs_close(h);
}

static void load_settings(void)
{
    nvs_handle_t h;
    uint32_t v;
    s_last_id = FIRST_FILE_ID;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_u32(h, "bound", &v) == ESP_OK) s_bound = v != 0;
    if (nvs_get_u32(h, "last_id", &v) == ESP_OK && v > s_last_id) s_last_id = v;
    nvs_close(h);
}

static uint32_t next_file_id(void)
{
    time_t now = time(NULL);
    uint32_t id = (s_time_synced && now > 0) ? (uint32_t)now : 0;
    if (id <= s_last_id) id = s_last_id + 1;
    s_last_id = id;
    // 文件 id 必须跨重启单调递增(Mac 端 App 按 id 排序取最新)。每次开麦写一次 NVS。
    nvs_save_u32("last_id", id);
    return id;
}

static uint32_t now_s(void)
{
    time_t now = time(NULL);
    return s_time_synced && now > 0 ? (uint32_t)now : s_last_id;
}

// ---------------------------------------------------------------- 发送

static void send_frame(uint8_t status, uint8_t type, uint8_t id, const uint8_t *payload, size_t len)
{
    uint8_t buf[160];
    size_t n = sc_frame_build(buf, sizeof(buf), status, type, id, payload, len);
    if (n == 0) {
        ESP_LOGE(TAG, "应答过长 %02X/%02X len=%u", type, id, (unsigned)len);
        return;
    }
    if (!sc_ble_subscribed()) return;
    esp_err_t err = sc_ble_send(buf, n, 1000);
    if (err != ESP_OK) ESP_LOGW(TAG, "发送 %02X/%02X 失败: %s", type, id, esp_err_to_name(err));
}

static uint32_t file_seconds(uint32_t file_id)
{
    lock();
    const mic_file_t *f = mic_store_get(&s_store, file_id);
    uint32_t dur = f ? f->frames / MIC_FRAMES_PER_SEC : 0;
    unlock();
    return dur;
}

static void send_record_status(void)
{
    uint8_t p[5] = { s_rec_status };
    size_t n = 1;
    if (s_rec_status == SC_REC_STOPPED) {
        // 停止时附带时长(秒)。Mac 端 App 把首字节 00 识别为"设备端结束收音"。
        sc_wr32(p + 1, s_rec_file ? file_seconds(s_rec_file) : 0);
        n = 5;
    }
    send_frame(1, SC_T_AUDIO, SC_ID_RECORD, p, n);
    if (s_rec_status == SC_REC_RECORDING && s_rec_file) {
        // 1A 06:告诉客户端正在录的文件 id(Mac 端 App 据此开实时流)。
        uint8_t q[5];
        sc_wr32(q, s_rec_file);
        q[4] = 1;
        send_frame(1, SC_T_FILE, SC_ID_RECORD_FILE, q, sizeof(q));
    }
}

static void build_devinfo(sc_devinfo_t *info)
{
    memset(info, 0, sizeof(*info));
    info->battery_bucket = sc_battery_bucket(s_battery_soc);
    info->box_battery_bucket = info->battery_bucket;
    strlcpy(info->firmware, MIC_FIRMWARE_VERSION, sizeof(info->firmware));
    strlcpy(info->box_firmware, MIC_FIRMWARE_VERSION, sizeof(info->box_firmware));
    strlcpy(info->wifi_firmware, MIC_FIRMWARE_VERSION, sizeof(info->wifi_firmware));
    strlcpy(info->serial, s_serial, sizeof(info->serial));
    // 不存录音:报告一个固定的"容量",剩余空间始终充足,客户端不会提示存储已满。
    info->total_kb = 4096;
    info->free_kb = 4096;
    // 没有充电盒:用本机 MAC 末字节翻转作盒子 MAC(客户端拒绝全相同的填充值)。
    memcpy(info->box_mac, s_mac, 6);
    info->box_mac[5] ^= 0x01;
    info->record_status = s_rec_status;
}

static size_t build_file_list(uint8_t *out, size_t cap, uint16_t page, bool with_end)
{
    sc_file_entry_t entries[MIC_STORE_FILES];
    lock();
    size_t count = mic_store_list(&s_store, entries, MIC_STORE_FILES);
    const mic_file_t *live = mic_store_live(&s_store);
    uint32_t cur = live ? live->file_id : 0;
    int32_t dur = live ? (int32_t)(live->frames / MIC_FRAMES_PER_SEC) : 0;
    unlock();
    return sc_build_file_list(out, cap, entries, count, page, with_end, cur, dur);
}

// ---------------------------------------------------------------- BLE 推流作业

static void job_set(uint32_t file_id, uint32_t start_seq, bool realtime)
{
    lock();
    s_job.gen++;
    s_job.active = true;
    s_job.file_id = file_id;
    s_job.start_seq = start_seq;
    s_job.realtime = realtime;
    unlock();
    xTaskNotifyGive(s_xfer_task);
}

static void job_cancel(void)
{
    lock();
    s_job.gen++;
    s_job.active = false;
    unlock();
    xTaskNotifyGive(s_xfer_task);
}

static bool job_current(uint32_t gen)
{
    lock();
    bool same = s_job.gen == gen && s_job.active;
    unlock();
    return same;
}

static uint8_t s_xfer_bufs[XFER_BLE_UNITS][SC_UNIT_DATA];
static uint8_t s_xfer_lens[XFER_BLE_UNITS];
static uint8_t s_xfer_frame[SC_FRAME_OVERHEAD + XFER_BLE_UNITS * SC_UNIT_SIZE];

static void xfer_run(const job_t *job)
{
    sc_xfer_file_t file = { .file_id = job->file_id };
    sc_session_t session;
    uint32_t seq;
    bool exists;

    lock();
    const mic_file_t *f = mic_store_get(&s_store, job->file_id);
    exists = f != NULL;
    if (f) {
        file.size = f->frames * SC_UNIT_DATA;
        memcpy(file.file_key, f->file_key, 32);
        memcpy(file.nonce, f->nonce, 16);
    }
    session = s_session;
    seq = job->realtime ? mic_store_rt_start(&s_store, job->file_id, job->start_seq) : job->start_seq;
    unlock();

    if (!exists) {
        ESP_LOGW(TAG, "请求的文件不存在: %lu", (unsigned long)job->file_id);
        size_t n = sc_xfer_head_frame(s_xfer_frame, sizeof(s_xfer_frame), NULL, &file, 1);
        sc_ble_send(s_xfer_frame, n, 2000);
        n = sc_xfer_done_frame(s_xfer_frame, sizeof(s_xfer_frame), job->file_id);
        sc_ble_send(s_xfer_frame, n, 2000);
        return;
    }
    size_t n = sc_xfer_head_frame(s_xfer_frame, sizeof(s_xfer_frame), &session, &file, 0);
    if (sc_ble_send(s_xfer_frame, n, 2000) != ESP_OK) return;

    if (seq != job->start_seq) {
        ESP_LOGI(TAG, "实时流从帧 %lu 跳到 %lu(只推最新音频)", (unsigned long)job->start_seq,
                 (unsigned long)seq);
    }
    s_xfer_file = job->file_id;
    s_xfer_sent = 0;
    s_xfer_realtime = job->realtime;
    s_xfer_busy = true;
    ESP_LOGI(TAG, "BLE %s推流 %lu 从帧 %lu(%s)", job->realtime ? "实时" : "离线",
             (unsigned long)job->file_id, (unsigned long)seq, file.encrypt ? "加密" : "明文");
    bool done = false;
    while (job_current(job->gen) && sc_ble_subscribed()) {
        lock();
        int got = mic_store_read(&s_store, job->file_id, &seq, s_xfer_bufs, s_xfer_lens, XFER_BLE_UNITS);
        bool more = got > 0 || mic_store_more(&s_store, job->file_id, seq);
        unlock();
        if (got > 0) {
            n = sc_xfer_slice_frame(s_xfer_frame, sizeof(s_xfer_frame), &file, seq,
                                    (const uint8_t (*)[SC_UNIT_DATA])s_xfer_bufs, s_xfer_lens, (size_t)got);
            esp_err_t err = sc_ble_send(s_xfer_frame, n, 3000);
            // 链路暂时拥塞(一包都没发出):保持作业,重读同一位置(可能已被新帧挤掉,会自动前移)。
            if (err == ESP_ERR_TIMEOUT) continue;
            if (err != ESP_OK) break;
            seq += (uint32_t)got;
            s_xfer_sent += (uint32_t)got;
            continue;
        }
        // 已追上。文件已结束且读完,或离线请求的音频已不在内存:完成。
        if (!more || !job->realtime) {
            done = true;
            break;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(40));
    }
    if (done) {
        n = sc_xfer_done_frame(s_xfer_frame, sizeof(s_xfer_frame), job->file_id);
        sc_ble_send(s_xfer_frame, n, 2000);
        ESP_LOGI(TAG, "BLE 推流完成 %lu(推送 %lu 帧)", (unsigned long)job->file_id,
                 (unsigned long)s_xfer_sent);
    }
    s_xfer_busy = false;
}

static void xfer_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        job_t job;
        lock();
        job = s_job;
        unlock();
        if (!job.active) continue;
        xfer_run(&job);
        lock();
        if (s_job.gen == job.gen) s_job.active = false;
        bool again = s_job.active;
        unlock();
        if (again) xTaskNotifyGive(s_xfer_task);
    }
}

// ---------------------------------------------------------------- 收音控制

// 编码任务回调:追加到内存(持锁时间极短),唤醒推流任务。
static void on_audio_frame(const uint8_t *frame, uint8_t len, void *ctx)
{
    (void)ctx;
    lock();
    mic_store_append(&s_store, frame, len);
    unlock();
    if (s_xfer_busy && s_xfer_realtime) xTaskNotifyGive(s_xfer_task);
}

static bool record_start(void)
{
    if (s_rec_status == SC_REC_RECORDING) return true;
    if (s_rec_status == SC_REC_STOPPED) {
        uint8_t key[32], nonce[16];
        sc_crypto_random(key, sizeof(key));
        sc_crypto_random_iv(nonce);
        uint32_t id = next_file_id();
        lock();
        bool ok = mic_store_begin(&s_store, id, now_s(), key, nonce);
        unlock();
        memset(key, 0, sizeof(key));
        if (!ok) {
            toast("无法开始收音");
            return false;
        }
        s_rec_file = id;
    }
    if (sc_audio_start() != ESP_OK) {
        if (s_rec_status == SC_REC_STOPPED) {
            lock();
            mic_store_end(&s_store, now_s());
            unlock();
        }
        toast("麦克风不可用");
        return false;
    }
    lock();
    s_rec_status = SC_REC_RECORDING;
    unlock();
    s_orphan_since = 0;
    wake_screen();
    ESP_LOGI(TAG, "开麦:文件 %lu", (unsigned long)s_rec_file);
    return true;
}

static void record_pause(void)
{
    if (s_rec_status != SC_REC_RECORDING) return;
    sc_audio_stop();
    lock();
    s_rec_status = SC_REC_PAUSED;
    unlock();
    ESP_LOGI(TAG, "收音暂停");
}

static void record_stop(void)
{
    if (s_rec_status == SC_REC_STOPPED) return;
    sc_audio_stop();
    lock();
    mic_store_end(&s_store, now_s());
    const mic_file_t *f = mic_store_get(&s_store, s_rec_file);
    uint32_t secs = f ? f->frames / MIC_FRAMES_PER_SEC : 0;
    s_total_live_s += secs;
    s_rec_status = SC_REC_STOPPED;
    unlock();
    // 实时推流任务读完剩余帧后发 1A0A。
    xTaskNotifyGive(s_xfer_task);
    wake_screen();
    ESP_LOGI(TAG, "关麦:文件 %lu,时长 %lu s", (unsigned long)s_rec_file, (unsigned long)secs);
}

// ---------------------------------------------------------------- 配对

static void set_bound(bool bound)
{
    lock();
    s_bound = bound;
    unlock();
    nvs_save_u32("bound", bound);
    sc_ble_adv_state_t adv = { .bound = bound };
    sc_ble_set_adv_state(&adv);
}

static void bind_confirm(void)
{
    s_bind_deadline = 0;
    s_bind_pending = false;
    set_bound(true);
    send_frame(1, SC_T_BIND, SC_ID_BIND_CONFIRM, NULL, 0);
    toast("配对成功");
    ESP_LOGI(TAG, "配对已确认");
}

static void bind_cancel(const char *why)
{
    if (!s_bind_deadline) return;
    s_bind_deadline = 0;
    s_bind_pending = false;
    toast(why);
    ESP_LOGI(TAG, "配对未确认");
}

// ---------------------------------------------------------------- 命令处理

static void handle_cmd(const sc_cmd_t *cmd, void *ctx)
{
    (void)ctx;
    uint8_t p[160];
    size_t n;
    ESP_LOGI(TAG, "命令 %02X/%02X len=%u%s", cmd->type, cmd->id, (unsigned)cmd->payload_len,
             cmd->checksum_ok ? "" : " (校验和错误)");
    // Mac 端 App 每 5 分钟轮询一次设备信息、对时、文件列表:这些被动查询不算"在用",
    // 否则连接空闲休眠永远不会触发。
    const bool is_file = cmd->type == SC_T_FILE || cmd->type == SC_T_FILE_ALT;
    const bool passive =
        (cmd->type == SC_T_DEVICE && (cmd->id == SC_ID_DEVICE_INFO || cmd->id == SC_ID_SYNC_TIME)) ||
        (is_file && (cmd->id == SC_ID_FILE_LIST || cmd->id == SC_ID_FILE_HEAD)) ||
        (cmd->type == INPUT_VENDOR_TYPE && cmd->id == INPUT_CMD_GET) ||
        cmd->type == SC_T_SETTINGS;
    if (!passive) {
        lock();
        s_last_active_ms = now_ms();
        unlock();
    }

    switch (cmd->type) {
    case SC_T_DEVICE:
        if (cmd->id == SC_ID_DEVICE_INFO) {
            sc_devinfo_t info;
            build_devinfo(&info);
            n = sc_build_devinfo(p, sizeof(p), &info);
            send_frame(1, SC_T_DEVICE, SC_ID_DEVICE_INFO, p, n);
        } else if (cmd->id == SC_ID_SYNC_TIME && cmd->payload_len >= 4) {
            struct timeval tv = { .tv_sec = (time_t)sc_rd32(cmd->payload), .tv_usec = 0 };
            settimeofday(&tv, NULL);
            int tz = cmd->payload_len >= 5 ? (int8_t)cmd->payload[4] : 0;
            char tzs[16];
            // POSIX TZ 符号与 UTC 偏移相反:UTC+8 → "UTC-8"。
            snprintf(tzs, sizeof(tzs), "UTC%+d", -tz);   // glyph-check: ignore
            setenv("TZ", tzs, 1);
            tzset();
            lock();
            s_time_synced = true;
            unlock();
            send_frame(1, SC_T_DEVICE, SC_ID_SYNC_TIME, NULL, 0);
        } else if (cmd->id == SC_ID_RESET) {
            send_frame(1, SC_T_DEVICE, SC_ID_RESET, NULL, 0);
            s_reset_at = now_ms() + 500;
            toast("恢复出厂设置");
        } else {
            send_frame(0, SC_T_DEVICE, cmd->id, NULL, 0);   // OTA 等不支持
        }
        break;

    case SC_T_AUDIO:
        if (cmd->id == SC_ID_RECORD && cmd->payload_len >= 1) {
            switch (cmd->payload[0]) {
            case SC_REC_RECORDING: {
                bool was_stopped = s_rec_status == SC_REC_STOPPED;
                if (record_start() && was_stopped) toast("Mac 已开麦");
                break;
            }
            case SC_REC_PAUSED:
                record_pause();
                break;
            case SC_REC_STOPPED:
                if (s_rec_status != SC_REC_STOPPED) {
                    record_stop();
                    toast("Mac 已关麦");
                }
                break;
            default:
                break;
            }
            send_record_status();
        }
        break;

    case SC_T_FILE:
    case SC_T_FILE_ALT:
        switch (cmd->id) {
        case SC_ID_FILE_LIST: {
            uint16_t page = cmd->payload_len >= 2 ? sc_rd16(cmd->payload) : 0;
            n = build_file_list(p, sizeof(p), page, cmd->type == SC_T_FILE_ALT);
            send_frame(1, cmd->type, SC_ID_FILE_LIST, p, n);
            break;
        }
        case SC_ID_FILE_HEAD: {
            sc_transfer_req_t req;
            if (sc_parse_transfer_req(cmd, &req)) {
                job_set(req.file_id, req.transferred / SC_UNIT_DATA, req.realtime);
            }
            break;
        }
        case SC_ID_FILE_DELETE:
            if (cmd->payload_len >= 4) {
                uint32_t id = sc_rd32(cmd->payload);
                lock();
                bool ok = mic_store_delete(&s_store, id);
                unlock();
                send_frame(ok ? 1 : 0, SC_T_FILE, SC_ID_FILE_DELETE, cmd->payload, 4);
            }
            break;
        case SC_ID_BT_START:
        case SC_ID_BT_STOP:
            // 没有经典蓝牙 SPP:确认即可,数据走 BLE 通知。
            send_frame(1, SC_T_FILE, cmd->id, cmd->payload, cmd->payload_len ? 1 : 0);
            break;
        case SC_ID_WIFI_CONFIG:
            // 麦克风固件不做 Wi-Fi 批量导出(音频不落盘,没有可导出的内容)。
            send_frame(0, SC_T_FILE, SC_ID_WIFI_CONFIG, NULL, 0);
            break;
        case SC_ID_WIFI_CLOSE:
            send_frame(1, SC_T_FILE, SC_ID_WIFI_CLOSE, NULL, 0);
            break;
        default:
            break;
        }
        break;

    case SC_T_BIND:
        if (cmd->id == SC_ID_BIND && cmd->payload_len >= 1) {
            bool bind = cmd->payload[0] == 1;
            send_frame(1, SC_T_BIND, SC_ID_BIND, cmd->payload, 1);
            if (bind) {
                // 与原机一致:应答 0x87 后等用户在设备上按键,再发 0x88 确认。
                s_bind_deadline = now_ms() + BIND_CONFIRM_MS;
                s_bind_pending = true;
                toast_for("按 OK 确认配对", BIND_CONFIRM_MS);
                ESP_LOGI(TAG, "配对请求:等待按 OK 确认");
            } else {
                s_bind_deadline = 0;
                s_bind_pending = false;
                set_bound(false);
                toast("已解除配对");
            }
        }
        break;

    case SC_T_SETTINGS:
        if (cmd->id == SC_ID_FINDMY && cmd->payload_len >= 1) {
            send_frame(1, SC_T_SETTINGS, SC_ID_FINDMY, cmd->payload, 1);
        }
        break;

    case SC_T_ENCRYPT:
        if (cmd->id == SC_ID_ENCRYPT_KEY && cmd->payload_len >= SC_PUBKEY_LEN) {
            uint8_t reply[SC_PUBKEY_LEN + SC_KEY_LEN];
            uint8_t key[SC_KEY_LEN];
            int64_t t0 = esp_timer_get_time();
            int rc = sc_crypto_handshake(cmd->payload, reply, reply + SC_PUBKEY_LEN, key);
            if (rc == 0) {
                lock();
                memcpy(s_session.key, key, sizeof(key));
                s_session.active = true;
                unlock();
                send_frame(1, SC_T_ENCRYPT, SC_ID_ENCRYPT_KEY, reply, sizeof(reply));
                ESP_LOGI(TAG, "ECDH 会话已建立(%lld ms)", (esp_timer_get_time() - t0) / 1000);
            } else {
                ESP_LOGW(TAG, "ECDH 握手失败: -0x%04x", -rc);
                send_frame(0, SC_T_ENCRYPT, SC_ID_ENCRYPT_KEY, NULL, 0);
            }
            memset(key, 0, sizeof(key));
        }
        break;

    case INPUT_VENDOR_TYPE: {
        bool ok;
        n = input_ctrl_vendor(cmd->id, cmd->payload, cmd->payload_len, p, sizeof(p), &ok);
        send_frame(ok ? 1 : 0, INPUT_VENDOR_TYPE, cmd->id, p, n);
        break;
    }

    default:
        break;
    }
}

static void on_ble_cmd(const sc_cmd_t *cmd, void *ctx)
{
    handle_cmd(cmd, ctx);
}

// ---------------------------------------------------------------- BLE 回调(NimBLE 任务)

static void post(ev_type_t type, const uint8_t *data, size_t len, uint8_t a)
{
    ev_t ev = { .type = type, .a = a };
    if (len > sizeof(ev.data)) len = sizeof(ev.data);
    if (len) memcpy(ev.data, data, len);
    ev.len = (uint16_t)len;
    if (xQueueSend(s_queue, &ev, pdMS_TO_TICKS(50)) != pdTRUE) ESP_LOGW(TAG, "事件队列满,丢弃 %d", type);
}

static void cb_connect(void) { post(EV_BLE_CONNECT, NULL, 0, 0); }
static void cb_disconnect(void) { post(EV_BLE_DISCONNECT, NULL, 0, 0); }
static void cb_subscribe(bool on) { post(EV_BLE_SUBSCRIBE, NULL, 0, on); }
static void cb_hid_change(void) { post(EV_INPUT, NULL, 0, 0); }
static void cb_rx(const uint8_t *data, size_t len)
{
    while (len > 0) {
        size_t n = len > EV_DATA_MAX ? EV_DATA_MAX : len;
        post(EV_BLE_RX, data, n, 0);
        data += n;
        len -= n;
    }
}

static void ble_start(void)
{
    static const sc_ble_cbs_t cbs = {
        .on_connect = cb_connect,
        .on_disconnect = cb_disconnect,
        .on_subscribe = cb_subscribe,
        .on_rx = cb_rx,
        .on_hid_change = cb_hid_change,
    };
    sc_ble_adv_state_t adv = { .bound = s_bound };
    esp_err_t err = sc_ble_start(&cbs, &adv);
    lock();
    s_link = err == ESP_OK ? MIC_LINK_ADVERTISING : MIC_LINK_OFF;
    s_connected = false;
    s_subscribed = false;
    s_link_change_ms = now_ms();
    unlock();
    if (err != ESP_OK) ESP_LOGE(TAG, "BLE 启动失败: %s", esp_err_to_name(err));
}

// ---------------------------------------------------------------- 事件处理

static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (btn != BSP_BTN_OK) return;
    if (s_bind_deadline && (ev == BSP_BTN_CLICK || ev == BSP_BTN_LONG)) {
        if (s_subscribed) bind_confirm();
        else bind_cancel("配对已取消");
        return;
    }
    if (ev != BSP_BTN_CLICK) return;
    // OK 单击 = 开/关麦。关麦直接结束本条(18 82 00),Mac 端 App 会收尾并清理临时录音。
    if (s_rec_status == SC_REC_STOPPED) {
        if (record_start()) toast(s_subscribed ? "开始收音" : "开始收音（等待 Mac）");
    } else {
        record_stop();
        toast("已关麦");
    }
    send_record_status();
}

static void tick(void)
{
    static int64_t last_battery;
    static int64_t last_rssi;
    int64_t t = now_ms();

    if (t - last_battery >= BATTERY_POLL_MS || last_battery == 0) {
        last_battery = t;
        int soc = bsp_battery_soc();
        int mv = bsp_battery_mv();
        uint8_t bucket = sc_battery_bucket(soc);
        if (soc >= 0) hid_ble_set_battery((uint8_t)soc);
        lock();
        s_battery_soc = soc;
        s_battery_mv = mv;
        unlock();
        if (bucket != s_battery_bucket) {
            s_battery_bucket = bucket;
            uint8_t p[2] = { bucket, bucket };
            send_frame(1, SC_T_DEVICE, SC_ID_BATTERY, p, sizeof(p));
        }
    }
    if (s_subscribed && t - last_rssi >= 2000) {
        last_rssi = t;
        int8_t r = sc_ble_rssi();
        lock();
        s_rssi = r;
        unlock();
    }

    if (s_bind_deadline && t > s_bind_deadline) bind_cancel("配对超时");

    // 采集任务打开 codec 失败会自行退出:同步关麦并告诉 Mac,别一直显示收音中。
    if (s_rec_status == SC_REC_RECORDING && !sc_audio_active()) {
        ESP_LOGE(TAG, "采集任务已退出,关麦");
        record_stop();
        send_record_status();
        toast("麦克风不可用");
    }

    // 收音中的"活跃":推流中的会话不应被判空闲。
    bool streaming = s_xfer_busy && s_xfer_realtime && s_xfer_file == s_rec_file;
    if (s_rec_status != SC_REC_STOPPED || s_xfer_busy) {
        lock();
        s_last_active_ms = t;
        unlock();
    }

    // 收音中却没有 Mac 在接收(没连接、或连上了但没拉流):超时自动关麦,避免白白耗电。
    if (s_rec_status != SC_REC_STOPPED && !streaming) {
        if (s_orphan_since == 0) s_orphan_since = t;
        else if (t - s_orphan_since > ORPHAN_STOP_MS) {
            ESP_LOGW(TAG, "收音 %d s 无人接收,自动关麦", ORPHAN_STOP_MS / 1000);
            record_stop();
            send_record_status();
            toast("无人接收，已自动关麦");
        }
    } else {
        s_orphan_since = 0;
    }

    // 连接参数:推流/收音时快,空闲时慢(省电)。
    if (s_connected) {
        if (s_rec_status == SC_REC_RECORDING || s_xfer_busy || t - s_connected_at < CONNECT_FAST_MS) {
            s_fast_until = t + FAST_LINK_HOLD_MS;
        }
        static int64_t mouse_until;
        sc_ble_link_mode_t want = input_ctrl_link_pref();
        if (want == SC_BLE_LINK_MOUSE) mouse_until = t + MOUSE_LINK_HOLD_MS;
        else if (want == SC_BLE_LINK_KEYS && input_ctrl_mode() == INPUT_MODE_MOUSE && t < mouse_until) want = SC_BLE_LINK_MOUSE;
        // 鼠标档比快速档更快,推流时不必切回去。
        if (want != SC_BLE_LINK_MOUSE && t < s_fast_until) want = SC_BLE_LINK_FAST;
        sc_ble_set_link_mode(want);
    } else {
        lock();
        int64_t since = s_link_change_ms > s_last_active_ms ? s_link_change_ms : s_last_active_ms;
        unlock();
        sc_ble_set_adv_slow(t - since > ADV_FAST_MS);
    }

    if (s_reset_at && t >= s_reset_at) {
        ESP_LOGW(TAG, "恢复出厂设置");
        record_stop();
        nvs_handle_t h;
        if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            nvs_erase_all(h);
            nvs_commit(h);
            nvs_close(h);
        }
        input_ctrl_factory_reset();
        sc_ble_forget_bonds();
        esp_restart();
    }
}

static void do_sleep_prepare(void)
{
    if (s_rec_status != SC_REC_STOPPED) {
        record_stop();
        send_record_status();
        // 给推流任务一点时间把尾巴和 1A0A 发出去。
        for (int i = 0; i < 20 && s_xfer_busy; i++) vTaskDelay(pdMS_TO_TICKS(25));
    }
    job_cancel();
    if (s_connected) {
        sc_ble_disconnect();
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    sc_ble_stop();
    lock();
    s_link = MIC_LINK_OFF;
    unlock();
}

static void handle_event(const ev_t *ev)
{
    int64_t t = now_ms();
    switch (ev->type) {
    case EV_BLE_RX:
        sc_rx_feed(&s_rx, ev->data, ev->len, on_ble_cmd, NULL);
        break;
    case EV_BLE_CONNECT:
        sc_rx_init(&s_rx, true);
        s_connected_at = t;
        lock();
        s_connected = true;
        s_link = MIC_LINK_CONNECTING;
        s_link_change_ms = t;
        unlock();
        sc_ble_set_adv_slow(false);
        // 键鼠模式:请 Mac 配对 / 恢复加密(已绑定时无提示)。
        if (input_ctrl_mode() != INPUT_MODE_MIC) sc_ble_request_security();
        break;
    case EV_BLE_DISCONNECT:
        job_cancel();
        bind_cancel("配对已取消");
        lock();
        bool was_subscribed = s_subscribed;
        s_connected = false;
        s_subscribed = false;
        if (s_link != MIC_LINK_OFF) s_link = MIC_LINK_ADVERTISING;
        memset(&s_session, 0, sizeof(s_session));
        s_link_change_ms = t;
        unlock();
        sc_ble_set_adv_slow(false);
        if (was_subscribed) toast("连接已断开");
        break;
    case EV_BLE_SUBSCRIBE:
        lock();
        s_subscribed = ev->a != 0;
        if (s_connected) s_link = s_subscribed ? MIC_LINK_CONNECTED : MIC_LINK_CONNECTING;
        s_link_change_ms = t;
        unlock();
        if (s_subscribed) {
            toast("已连接");
            s_battery_bucket = 0xFF;            // 重新推送一次电量
        }
        break;
    case EV_KEY:
        on_key((bsp_btn_t)ev->a, (bsp_btn_ev_t)ev->b);
        break;
    case EV_INPUT: {
        input_mode_t mode = input_ctrl_mode();
        if (ev->a) {
            toast(input_mode_name(mode));
            if (s_connected && mode != INPUT_MODE_MIC) sc_ble_request_security();
        }
        if (s_subscribed) {
            uint8_t st[INPUT_STATE_SIZE];
            size_t n = input_ctrl_state(st, sizeof(st));
            if (n) send_frame(1, INPUT_VENDOR_TYPE, INPUT_CMD_GET, st, n);
        }
        break;
    }
    case EV_SLEEP:
        do_sleep_prepare();
        xSemaphoreGive(s_sleep_done);
        // 主任务接着关 I2C / 音频 / 屏幕:核心任务不能再跑 tick(会读电量计),就此停住。
        for (;;) vTaskDelay(portMAX_DELAY);
        break;
    }
}

static void core_task(void *arg)
{
    (void)arg;
    static ev_t ev;
    TickType_t last_tick = xTaskGetTickCount();
    for (;;) {
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(TICK_MS)) == pdTRUE) handle_event(&ev);
        if (xTaskGetTickCount() - last_tick >= pdMS_TO_TICKS(TICK_MS)) {
            last_tick = xTaskGetTickCount();
            tick();
        }
    }
}

// ---------------------------------------------------------------- 对外接口

esp_err_t mic_core_start(void)
{
    s_mutex = xSemaphoreCreateRecursiveMutex();
    s_sleep_done = xSemaphoreCreateBinary();
    s_queue = xQueueCreate(8, sizeof(ev_t));
    if (!s_mutex || !s_queue || !s_sleep_done) return ESP_ERR_NO_MEM;
    mic_store_init(&s_store);
    load_settings();
    sc_rx_init(&s_rx, true);
    int64_t t = now_ms();
    s_last_active_ms = s_last_wake_ms = s_link_change_ms = t;

    sc_ble_mac(s_mac);
    snprintf(s_serial, sizeof(s_serial), "apd3%02x%02x%02x%02x%02x%02x", s_mac[0], s_mac[1], s_mac[2],   // glyph-check: ignore
             s_mac[3], s_mac[4], s_mac[5]);

    esp_err_t err = sc_audio_init(on_audio_frame, NULL);
    if (err != ESP_OK) ESP_LOGE(TAG, "音频初始化失败: %s(无法收音)", esp_err_to_name(err));

    if (xTaskCreate(xfer_task, "mic_xfer", 6144, NULL, 5, &s_xfer_task) != pdPASS) return ESP_ERR_NO_MEM;
    if (xTaskCreate(core_task, "mic_core", 6144, NULL, 5, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    ble_start();
    return ESP_OK;
}

bool mic_core_bind_pending(void)
{
    return s_bind_pending;
}

void mic_core_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (!s_queue) return;
    ev_t e = { .type = EV_KEY, .a = (uint8_t)btn, .b = (uint8_t)ev };
    xQueueSend(s_queue, &e, 0);
}

void mic_core_note_activity(void)
{
    if (!s_mutex) return;
    lock();
    s_last_active_ms = now_ms();
    unlock();
}

void mic_core_toggle_mic(void)
{
    mic_core_key(BSP_BTN_OK, BSP_BTN_CLICK);
}

void mic_core_input_changed(bool mode_changed)
{
    if (!s_queue) return;
    ev_t e = { .type = EV_INPUT, .a = mode_changed };
    xQueueSend(s_queue, &e, 0);
}

void mic_core_note_user(void)
{
    if (!s_mutex) return;
    wake_screen();
}

void mic_core_prepare_sleep(void)
{
    if (!s_queue) return;
    ev_t e = { .type = EV_SLEEP };
    xSemaphoreTake(s_sleep_done, 0);
    if (xQueueSend(s_queue, &e, pdMS_TO_TICKS(200)) != pdTRUE) return;
    if (xSemaphoreTake(s_sleep_done, pdMS_TO_TICKS(6000)) != pdTRUE) {
        ESP_LOGW(TAG, "等待核心任务进入休眠准备超时");
    }
}

void mic_core_snapshot(mic_snapshot_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_mutex) return;
    int64_t t = now_ms();
    lock();
    out->link = s_link;
    out->session = s_session.active;
    out->bound = s_bound;
    out->bind_pending = s_bind_pending;
    out->state = s_rec_status == SC_REC_RECORDING ? MIC_STATE_LIVE
               : s_rec_status == SC_REC_PAUSED    ? MIC_STATE_PAUSED
                                                  : MIC_STATE_OFF;
    const mic_file_t *live = mic_store_live(&s_store);
    out->live_seconds = live ? live->frames / MIC_FRAMES_PER_SEC : 0;
    out->total_live_s = s_total_live_s + out->live_seconds;
    out->battery_soc = s_battery_soc;
    out->battery_mv = s_battery_mv;
    out->rssi = s_rssi;
    memcpy(out->mac, s_mac, 6);
    if (t < s_toast_until) strlcpy(out->toast, s_toast, sizeof(out->toast));
    out->last_active_ms = s_last_active_ms;
    out->last_wake_ms = s_last_wake_ms;
    out->link_change_ms = s_link_change_ms;
    unlock();
    out->level = sc_audio_level();
    out->streaming = s_xfer_busy && s_xfer_realtime && out->state != MIC_STATE_OFF;
    out->stream_frames = out->streaming ? s_xfer_sent : 0;
    out->mtu = sc_ble_mtu();
    out->conn_itvl_x125 = sc_ble_conn_interval();
}
