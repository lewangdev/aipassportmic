// main/hid_ble.c —— BLE HID / 设备信息 / 电量服务。见 hid_ble.h。
#include "hid_ble.h"

#include <string.h>

#include "esp_log.h"
#include "host/ble_hs.h"

static const char *TAG = "hid_ble";

#define RID_KEYBOARD 1
#define RID_CONSUMER 2
#define RID_MOUSE    3

static const uint8_t REPORT_MAP[] = {
    // ---- 键盘(Report ID 1)----
    0x05, 0x01,       // Usage Page (Generic Desktop)
    0x09, 0x06,       // Usage (Keyboard)
    0xA1, 0x01,       // Collection (Application)
    0x85, RID_KEYBOARD,
    0x05, 0x07,       //   Usage Page (Keyboard/Keypad)
    0x19, 0xE0,       //   Usage Minimum (Left Control)
    0x29, 0xE7,       //   Usage Maximum (Right GUI)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x01,       //   Logical Maximum (1)
    0x75, 0x01,       //   Report Size (1)
    0x95, 0x08,       //   Report Count (8)
    0x81, 0x02,       //   Input (Data, Var, Abs) —— 修饰键
    0x95, 0x01,       //   Report Count (1)
    0x75, 0x08,       //   Report Size (8)
    0x81, 0x01,       //   Input (Const) —— 保留
    0x95, 0x06,       //   Report Count (6)
    0x75, 0x08,       //   Report Size (8)
    0x15, 0x00,       //   Logical Minimum (0)
    0x26, 0xFF, 0x00, //   Logical Maximum (255)
    0x05, 0x07,       //   Usage Page (Keyboard/Keypad)
    0x19, 0x00,       //   Usage Minimum (0)
    0x2A, 0xFF, 0x00, //   Usage Maximum (255)
    0x81, 0x00,       //   Input (Data, Array) —— 按下的键
    0xC0,             // End Collection

    // ---- 媒体键(Report ID 2)----
    0x05, 0x0C,       // Usage Page (Consumer)
    0x09, 0x01,       // Usage (Consumer Control)
    0xA1, 0x01,       // Collection (Application)
    0x85, RID_CONSUMER,
    0x15, 0x00,       //   Logical Minimum (0)
    0x26, 0xFF, 0x03, //   Logical Maximum (0x3FF)
    0x19, 0x00,       //   Usage Minimum (0)
    0x2A, 0xFF, 0x03, //   Usage Maximum (0x3FF)
    0x75, 0x10,       //   Report Size (16)
    0x95, 0x01,       //   Report Count (1)
    0x81, 0x00,       //   Input (Data, Array)
    0xC0,             // End Collection

    // ---- 鼠标(Report ID 3)----
    0x05, 0x01,       // Usage Page (Generic Desktop)
    0x09, 0x02,       // Usage (Mouse)
    0xA1, 0x01,       // Collection (Application)
    0x85, RID_MOUSE,
    0x09, 0x01,       //   Usage (Pointer)
    0xA1, 0x00,       //   Collection (Physical)
    0x05, 0x09,       //     Usage Page (Button)
    0x19, 0x01,       //     Usage Minimum (1)
    0x29, 0x03,       //     Usage Maximum (3)
    0x15, 0x00,       //     Logical Minimum (0)
    0x25, 0x01,       //     Logical Maximum (1)
    0x95, 0x03,       //     Report Count (3)
    0x75, 0x01,       //     Report Size (1)
    0x81, 0x02,       //     Input (Data, Var, Abs)
    0x95, 0x01,       //     Report Count (1)
    0x75, 0x05,       //     Report Size (5)
    0x81, 0x03,       //     Input (Const) —— 填充
    0x05, 0x01,       //     Usage Page (Generic Desktop)
    0x09, 0x30,       //     Usage (X)
    0x09, 0x31,       //     Usage (Y)
    0x16, 0x01, 0x80, //     Logical Minimum (-32767)
    0x26, 0xFF, 0x7F, //     Logical Maximum (32767)
    0x75, 0x10,       //     Report Size (16)
    0x95, 0x02,       //     Report Count (2)
    0x81, 0x06,       //     Input (Data, Var, Rel)
    0x09, 0x38,       //     Usage (Wheel)
    0x15, 0x81,       //     Logical Minimum (-127)
    0x25, 0x7F,       //     Logical Maximum (127)
    0x75, 0x08,       //     Report Size (8)
    0x95, 0x01,       //     Report Count (1)
    0x81, 0x06,       //     Input (Data, Var, Rel)
    0x05, 0x0C,       //     Usage Page (Consumer)
    0x0A, 0x38, 0x02, //     Usage (AC Pan)
    0x15, 0x81,       //     Logical Minimum (-127)
    0x25, 0x7F,       //     Logical Maximum (127)
    0x75, 0x08,       //     Report Size (8)
    0x95, 0x01,       //     Report Count (1)
    0x81, 0x06,       //     Input (Data, Var, Rel)
    0xC0,             //   End Collection
    0xC0,             // End Collection
};

// HID Information:bcdHID 1.11、国家码 0、flags(bit1 NormallyConnectable)
static const uint8_t HID_INFO[] = { 0x11, 0x01, 0x00, 0x02 };
// PnP ID:来源 0x02(USB-IF)、VID 0x303A(Espressif)、PID、版本
static const uint8_t PNP_ID[] = { 0x02, 0x3A, 0x30, 0x41, 0x4D, 0x00, 0x01 };
static const char MANUFACTURER[] = "FoloToy";

// Report Reference:[Report ID][类型 1 = Input]
static const uint8_t REF_KEYBOARD[] = { RID_KEYBOARD, 0x01 };
static const uint8_t REF_CONSUMER[] = { RID_CONSUMER, 0x01 };
static const uint8_t REF_MOUSE[] = { RID_MOUSE, 0x01 };

static const ble_uuid16_t UUID_HID = BLE_UUID16_INIT(0x1812);
static const ble_uuid16_t UUID_HID_INFO = BLE_UUID16_INIT(0x2A4A);
static const ble_uuid16_t UUID_REPORT_MAP = BLE_UUID16_INIT(0x2A4B);
static const ble_uuid16_t UUID_CONTROL_POINT = BLE_UUID16_INIT(0x2A4C);
static const ble_uuid16_t UUID_REPORT = BLE_UUID16_INIT(0x2A4D);
static const ble_uuid16_t UUID_PROTOCOL_MODE = BLE_UUID16_INIT(0x2A4E);
static const ble_uuid16_t UUID_REPORT_REF = BLE_UUID16_INIT(0x2908);
static const ble_uuid16_t UUID_DIS = BLE_UUID16_INIT(0x180A);
static const ble_uuid16_t UUID_PNP_ID = BLE_UUID16_INIT(0x2A50);
static const ble_uuid16_t UUID_MANUFACTURER = BLE_UUID16_INIT(0x2A29);
static const ble_uuid16_t UUID_BAS = BLE_UUID16_INIT(0x180F);
static const ble_uuid16_t UUID_BATTERY_LEVEL = BLE_UUID16_INIT(0x2A19);

static uint16_t s_kb_handle, s_cc_handle, s_ms_handle, s_batt_handle;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_encrypted;
static volatile bool s_sub_kb, s_sub_cc, s_sub_ms, s_sub_batt;
static volatile uint8_t s_battery = 100;
static uint8_t s_protocol_mode = 1;   // 1 = Report 协议(不支持 Boot 协议)

static int append(struct ble_gatt_access_ctxt *ctxt, const void *data, size_t len)
{
    return os_mbuf_append(ctxt->om, data, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int read_const(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR && ctxt->op != BLE_GATT_ACCESS_OP_READ_DSC) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    const uint8_t *p = arg;
    if (p == REPORT_MAP) return append(ctxt, REPORT_MAP, sizeof(REPORT_MAP));
    if (p == HID_INFO) return append(ctxt, HID_INFO, sizeof(HID_INFO));
    if (p == PNP_ID) return append(ctxt, PNP_ID, sizeof(PNP_ID));
    if (p == (const uint8_t *)MANUFACTURER) return append(ctxt, MANUFACTURER, strlen(MANUFACTURER));
    return append(ctxt, p, 2);   // Report Reference
}

static int report_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    // 读报告返回"全部松开"。
    static const uint8_t zero[8] = { 0 };
    return append(ctxt, zero, (size_t)(uintptr_t)arg);
}

static int protocol_mode_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) return append(ctxt, &s_protocol_mode, 1);
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) return 0;   // 只支持 Report 协议,忽略切换
    return BLE_ATT_ERR_UNLIKELY;
}

static int control_point_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    // 主机挂起 / 退出挂起通知,本机不需要处理。
    return ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR ? 0 : BLE_ATT_ERR_UNLIKELY;
}

static int battery_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint8_t v = s_battery;
    return append(ctxt, &v, 1);
}

#define ENC_READ (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC)
#define DSC_ENC_READ (BLE_ATT_F_READ | BLE_ATT_F_READ_ENC)

const struct ble_gatt_svc_def HID_BLE_SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_DIS.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = &UUID_PNP_ID.u, .access_cb = read_const, .arg = (void *)PNP_ID, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = &UUID_MANUFACTURER.u, .access_cb = read_const, .arg = (void *)MANUFACTURER,
              .flags = BLE_GATT_CHR_F_READ },
            { 0 },
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_BAS.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = &UUID_BATTERY_LEVEL.u, .access_cb = battery_access,
              .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_batt_handle },
            { 0 },
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_HID.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = &UUID_HID_INFO.u, .access_cb = read_const, .arg = (void *)HID_INFO, .flags = ENC_READ },
            { .uuid = &UUID_REPORT_MAP.u, .access_cb = read_const, .arg = (void *)REPORT_MAP, .flags = ENC_READ },
            { .uuid = &UUID_CONTROL_POINT.u, .access_cb = control_point_access,
              .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC },
            { .uuid = &UUID_PROTOCOL_MODE.u, .access_cb = protocol_mode_access,
              .flags = ENC_READ | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC },
            {
                .uuid = &UUID_REPORT.u, .access_cb = report_access, .arg = (void *)(uintptr_t)8,
                .flags = ENC_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_kb_handle,
                .descriptors = (struct ble_gatt_dsc_def[]){
                    { .uuid = &UUID_REPORT_REF.u, .att_flags = DSC_ENC_READ, .access_cb = read_const,
                      .arg = (void *)REF_KEYBOARD },
                    { 0 },
                },
            },
            {
                .uuid = &UUID_REPORT.u, .access_cb = report_access, .arg = (void *)(uintptr_t)2,
                .flags = ENC_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_cc_handle,
                .descriptors = (struct ble_gatt_dsc_def[]){
                    { .uuid = &UUID_REPORT_REF.u, .att_flags = DSC_ENC_READ, .access_cb = read_const,
                      .arg = (void *)REF_CONSUMER },
                    { 0 },
                },
            },
            {
                .uuid = &UUID_REPORT.u, .access_cb = report_access, .arg = (void *)(uintptr_t)7,
                .flags = ENC_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_ms_handle,
                .descriptors = (struct ble_gatt_dsc_def[]){
                    { .uuid = &UUID_REPORT_REF.u, .att_flags = DSC_ENC_READ, .access_cb = read_const,
                      .arg = (void *)REF_MOUSE },
                    { 0 },
                },
            },
            { 0 },
        },
    },
    { 0 },
};

void hid_ble_on_connect(uint16_t conn)
{
    s_conn = conn;
    s_encrypted = false;
    s_sub_kb = s_sub_cc = s_sub_ms = s_sub_batt = false;
}

void hid_ble_on_disconnect(void)
{
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_encrypted = false;
    s_sub_kb = s_sub_cc = s_sub_ms = s_sub_batt = false;
}

void hid_ble_on_encrypted(bool encrypted)
{
    s_encrypted = encrypted;
}

bool hid_ble_on_subscribe(uint16_t attr_handle, bool notify)
{
    if (attr_handle == s_kb_handle) s_sub_kb = notify;
    else if (attr_handle == s_cc_handle) s_sub_cc = notify;
    else if (attr_handle == s_ms_handle) s_sub_ms = notify;
    else if (attr_handle == s_batt_handle) s_sub_batt = notify;
    else return false;
    ESP_LOGI(TAG, "HID 订阅 handle=%u notify=%d(键盘 %d 媒体 %d 鼠标 %d 电量 %d)", attr_handle, notify,
             s_sub_kb, s_sub_cc, s_sub_ms, s_sub_batt);
    return true;
}

bool hid_ble_encrypted(void) { return s_conn != BLE_HS_CONN_HANDLE_NONE && s_encrypted; }
bool hid_ble_keyboard_ready(void) { return hid_ble_encrypted() && (s_sub_kb || s_sub_cc); }
bool hid_ble_mouse_ready(void) { return hid_ble_encrypted() && s_sub_ms; }
bool hid_ble_host_attached(void) { return hid_ble_encrypted() && (s_sub_kb || s_sub_cc || s_sub_ms); }

static esp_err_t notify(uint16_t handle, bool subscribed, const uint8_t *data, uint16_t len)
{
    uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE || !s_encrypted || !subscribed) return ESP_ERR_INVALID_STATE;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    if (!om) return ESP_ERR_NO_MEM;
    int rc = ble_gatts_notify_custom(conn, handle, om);
    if (rc == BLE_HS_ENOMEM || rc == BLE_HS_EBUSY) return ESP_ERR_NO_MEM;   // 稍后重试
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t hid_ble_keyboard(uint8_t mods, const uint8_t keys[6])
{
    uint8_t r[8] = { mods, 0 };
    memcpy(&r[2], keys, 6);
    return notify(s_kb_handle, s_sub_kb, r, sizeof(r));
}

esp_err_t hid_ble_consumer(uint16_t usage)
{
    uint8_t r[2] = { (uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8) };
    return notify(s_cc_handle, s_sub_cc, r, sizeof(r));
}

esp_err_t hid_ble_mouse(uint8_t buttons, int16_t dx, int16_t dy, int8_t wheel, int8_t pan)
{
    uint8_t r[7] = {
        (uint8_t)(buttons & 0x07),
        (uint8_t)((uint16_t)dx & 0xFF), (uint8_t)((uint16_t)dx >> 8),
        (uint8_t)((uint16_t)dy & 0xFF), (uint8_t)((uint16_t)dy >> 8),
        (uint8_t)wheel, (uint8_t)pan,
    };
    return notify(s_ms_handle, s_sub_ms, r, sizeof(r));
}

void hid_ble_set_battery(uint8_t percent)
{
    if (percent > 100) percent = 100;
    if (percent == s_battery) return;
    s_battery = percent;
    uint16_t conn = s_conn;
    if (conn == BLE_HS_CONN_HANDLE_NONE || !s_sub_batt) return;
    ble_gatts_notify(conn, s_batt_handle);   // 值由 battery_access 读出
}
