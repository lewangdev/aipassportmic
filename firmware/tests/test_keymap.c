// tests/test_keymap.c —— 键位表线格式与手势识别的 host 测试。
#include "keymap.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define LOG_MAX 32

static char logbuf[LOG_MAX][24];
static int nlog;

static void push(const char *s)
{
    assert(nlog < LOG_MAX);
    snprintf(logbuf[nlog++], sizeof(logbuf[0]), "%s", s);
}

static void on_key(void *ctx, uint8_t mods, uint16_t code, bool down)
{
    (void)ctx;
    char s[24];
    snprintf(s, sizeof(s), "k%02X%s%s", code, mods ? "+m" : "", down ? "v" : "^");
    push(s);
}

static void on_consumer(void *ctx, uint16_t code, bool down)
{
    (void)ctx;
    char s[24];
    snprintf(s, sizeof(s), "c%02X%s", code, down ? "v" : "^");
    push(s);
}

static void on_mic(void *ctx) { (void)ctx; push("mic"); }
static void on_mode(void *ctx) { (void)ctx; push("mode"); }

static const km_sink_t SINK = { on_key, on_consumer, on_mic, on_mode };

static void expect(const char *const *want, int n)
{
    if (nlog != n) {
        fprintf(stderr, "expected %d events, got %d:", n, nlog);
        for (int i = 0; i < nlog; i++) fprintf(stderr, " %s", logbuf[i]);
        fprintf(stderr, "\n");
    }
    assert(nlog == n);
    for (int i = 0; i < n; i++) {
        if (strcmp(logbuf[i], want[i]) != 0) fprintf(stderr, "event %d: %s != %s\n", i, logbuf[i], want[i]);
        assert(strcmp(logbuf[i], want[i]) == 0);
    }
    nlog = 0;
}

#define EXPECT(...) do { const char *const w_[] = { __VA_ARGS__ }; expect(w_, (int)(sizeof(w_) / sizeof(w_[0]))); } while (0)
#define EXPECT_NONE() do { assert(nlog == 0); } while (0)

static void run(km_engine_t *e, uint32_t from, uint32_t to)
{
    for (uint32_t t = from; t <= to; t += 10) km_engine_tick(e, t);
}

static void test_wire(void)
{
    km_map_t m, d;
    km_default(&m);
    uint8_t buf[KM_WIRE_SIZE];
    km_encode(&m, buf);
    assert(buf[0] == KM_KEYBOARD && buf[2] == 0x52 && buf[3] == 0);
    assert(km_decode(&d, buf, sizeof(buf)));
    assert(memcmp(&m, &d, sizeof(m)) == 0);
    assert(!km_decode(&d, buf, sizeof(buf) - 1));

    // 保留位、非法类型、越界用法都被清掉
    buf[(KM_KEY_UP * KM_GESTURES + KM_G_HOLD) * 4] = KM_KEYBOARD;
    buf[(KM_KEY_UP * KM_GESTURES + KM_G_HOLD) * 4 + 2] = 0x04;
    buf[(KM_KEY_DOWN * KM_GESTURES + KM_G_CLICK) * 4] = 9;
    buf[(KM_KEY_OK * KM_GESTURES + KM_G_CLICK) * 4 + 1] = 0x10;   // 右侧修饰键不支持
    buf[(KM_KEY_OK * KM_GESTURES + KM_G_DOUBLE) * 4] = KM_CONSUMER;
    buf[(KM_KEY_OK * KM_GESTURES + KM_G_DOUBLE) * 4 + 2] = 0xCD;
    buf[(KM_KEY_OK * KM_GESTURES + KM_G_DOUBLE) * 4 + 1] = KM_MOD_GUI;
    assert(km_decode(&d, buf, sizeof(buf)));
    assert(d.a[KM_KEY_UP][KM_G_HOLD].type == KM_NONE);
    assert(d.a[KM_KEY_DOWN][KM_G_CLICK].type == KM_NONE);
    assert(d.a[KM_KEY_OK][KM_G_CLICK].type == KM_NONE);
    assert(d.a[KM_KEY_OK][KM_G_DOUBLE].type == KM_CONSUMER && d.a[KM_KEY_OK][KM_G_DOUBLE].mods == 0);
}

static void test_labels(void)
{
    char s[32];
    km_action_t a = { KM_KEYBOARD, KM_MOD_GUI | KM_MOD_SHIFT, 0x04 + ('Z' - 'A') };
    km_label(&a, s, sizeof(s));
    assert(strcmp(s, "Shift+Cmd+Z") == 0);
    a = (km_action_t){ KM_KEYBOARD, 0, 0x1E };
    km_label(&a, s, sizeof(s));
    assert(strcmp(s, "1") == 0);
    a = (km_action_t){ KM_KEYBOARD, KM_MOD_CTRL, 0x3B };
    km_label(&a, s, sizeof(s));
    assert(strcmp(s, "Ctrl+F2") == 0);
    a = (km_action_t){ KM_CONSUMER, 0, 0xCD };
    km_label(&a, s, sizeof(s));
    assert(strcmp(s, "Play/Pause") == 0);
    a = (km_action_t){ KM_NONE, 0, 0 };
    km_label(&a, s, sizeof(s));
    assert(strcmp(s, "-") == 0);
}

static void test_gestures(void)
{
    km_map_t m;
    km_default(&m);
    km_engine_t e;
    km_engine_init(&e, &m, &SINK, NULL);
    nlog = 0;

    // ▼ 有长按映射:单击在松开时发出
    km_engine_press(&e, KM_KEY_DOWN, 1000);
    run(&e, 1000, 1100);
    EXPECT_NONE();
    km_engine_release(&e, KM_KEY_DOWN, 1120);
    EXPECT("k51v", "k51^");
    assert(!km_engine_busy(&e));

    // ▼ 长按 = 退格,按住期间保持按下(系统自动连发),松开才抬起
    km_engine_press(&e, KM_KEY_DOWN, 2000);
    assert(km_engine_busy(&e));
    run(&e, 2000, 2440);
    EXPECT_NONE();
    run(&e, 2450, 3000);
    EXPECT("k2Av");
    assert(!km_engine_busy(&e));
    km_engine_release(&e, KM_KEY_DOWN, 3010);
    EXPECT("k2A^");

    // OK 单击:等双击窗口过去后才发回车
    km_engine_press(&e, KM_KEY_OK, 4000);
    km_engine_release(&e, KM_KEY_OK, 4080);
    EXPECT_NONE();
    assert(km_engine_busy(&e));
    run(&e, 4080, 4330);
    EXPECT_NONE();
    run(&e, 4340, 4400);
    EXPECT("k28v", "k28^");

    // OK 双击 = Esc,不再发回车
    km_engine_press(&e, KM_KEY_OK, 5000);
    km_engine_release(&e, KM_KEY_OK, 5080);
    run(&e, 5080, 5150);
    km_engine_press(&e, KM_KEY_OK, 5160);
    km_engine_release(&e, KM_KEY_OK, 5230);
    EXPECT("k29v", "k29^");
    run(&e, 5230, 6000);
    EXPECT_NONE();

    // OK 长按 = 开关麦
    km_engine_press(&e, KM_KEY_OK, 7000);
    run(&e, 7000, 7600);
    EXPECT("mic");
    km_engine_release(&e, KM_KEY_OK, 7700);
    EXPECT_NONE();

    // ▲ 长按固定为切换模式;▲ 单击 = 上
    km_engine_press(&e, KM_KEY_UP, 8000);
    run(&e, 8000, 8500);
    EXPECT("mode");
    km_engine_release(&e, KM_KEY_UP, 8600);
    EXPECT_NONE();
    km_engine_press(&e, KM_KEY_UP, 9000);
    km_engine_release(&e, KM_KEY_UP, 9100);
    EXPECT("k52v", "k52^");

    // 长按事件可能先于 tick 到达:release 先补判长按
    km_engine_press(&e, KM_KEY_DOWN, 10000);
    km_engine_release(&e, KM_KEY_DOWN, 10600);
    EXPECT("k2Av", "k2A^");

    // 待定的 OK 单击遇到别的键立即发出,顺序不乱
    km_engine_press(&e, KM_KEY_OK, 11000);
    km_engine_release(&e, KM_KEY_OK, 11050);
    km_engine_press(&e, KM_KEY_DOWN, 11100);
    EXPECT("k28v", "k28^");
    km_engine_release(&e, KM_KEY_DOWN, 11150);
    EXPECT("k51v", "k51^");
}

static void test_passthrough_and_reset(void)
{
    km_map_t m;
    memset(&m, 0, sizeof(m));
    m.a[KM_KEY_DOWN][KM_G_CLICK] = (km_action_t){ KM_KEYBOARD, KM_MOD_GUI, 0x19 };   // Cmd+V
    m.a[KM_KEY_OK][KM_G_CLICK] = (km_action_t){ KM_CONSUMER, 0, 0xCD };
    km_engine_t e;
    km_engine_init(&e, &m, &SINK, NULL);
    nlog = 0;

    // 只映射了单击:按下即发,松开即抬起
    km_engine_press(&e, KM_KEY_DOWN, 100);
    EXPECT("k19+mv");
    assert(!km_engine_busy(&e));
    km_engine_release(&e, KM_KEY_DOWN, 900);
    EXPECT("k19+m^");

    km_engine_press(&e, KM_KEY_OK, 1000);
    EXPECT("cCDv");
    // 切模式 / 休眠:按住的键被抬起
    km_engine_reset(&e);
    EXPECT("cCD^");
    km_engine_release(&e, KM_KEY_OK, 1100);
    EXPECT_NONE();

    // 中途换键位:这一次按下仍按旧的透传方式抬起
    km_engine_press(&e, KM_KEY_DOWN, 2000);
    EXPECT("k19+mv");
    km_map_t m2 = m;
    m2.a[KM_KEY_DOWN][KM_G_HOLD] = (km_action_t){ KM_KEYBOARD, 0, 0x2A };
    km_engine_set_map(&e, &m2);
    EXPECT("k19+m^");
    km_engine_release(&e, KM_KEY_DOWN, 2100);
    EXPECT_NONE();
}

int main(void)
{
    test_wire();
    test_labels();
    test_gestures();
    test_passthrough_and_reset();
    printf("test_keymap: PASS\n");
    return 0;
}
