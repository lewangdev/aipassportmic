// tests/test_mic_store.c —— 纯内存录音表与实时起点策略的 host 测试。
#include "mic_store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static mic_store_t s;
static const uint8_t KEY[32] = { 1 };
static const uint8_t NONCE[16] = { 2 };

static void push_frames(uint32_t n)
{
    uint8_t frame[40];
    for (uint32_t i = 0; i < n; i++) {
        memset(frame, (int)(i & 0xFF), sizeof(frame));
        assert(mic_store_append(&s, frame, sizeof(frame)));
    }
}

static void test_lifecycle(void)
{
    mic_store_init(&s);
    assert(mic_store_count(&s) == 0 && !mic_store_live(&s));
    assert(!mic_store_append(&s, (const uint8_t *)"x", 1));       // 没有 live 文件
    assert(!mic_store_end(&s, 10));

    assert(mic_store_begin(&s, 100, 1000, KEY, NONCE));
    assert(!mic_store_begin(&s, 101, 1000, KEY, NONCE));           // 已有 live 文件
    assert(!mic_store_begin(&s, 0, 1000, KEY, NONCE));
    push_frames(120);
    const mic_file_t *f = mic_store_get(&s, 100);
    assert(f && f->live && f->frames == 120 && memcmp(f->file_key, KEY, 32) == 0);
    assert(!mic_store_delete(&s, 100));                            // live 文件不能删
    assert(mic_store_end(&s, 1003));
    assert(!f->live && f->end_time == 1003);

    sc_file_entry_t list[MIC_STORE_FILES];
    assert(mic_store_list(&s, list, MIC_STORE_FILES) == 1);
    assert(list[0].file_id == 100 && list[0].size == 120 * SC_UNIT_DATA && list[0].end_time == 1003);

    assert(mic_store_delete(&s, 100));
    assert(!mic_store_delete(&s, 100));
    assert(mic_store_count(&s) == 0 && s.ring_file == 0);

    // end_time 不早于 start_time(时钟未同步时 now_s 可能回退)
    assert(mic_store_begin(&s, 200, 5000, KEY, NONCE));
    assert(mic_store_end(&s, 10));
    assert(mic_store_get(&s, 200)->end_time == 5000);
    assert(!mic_store_begin(&s, 200, 5000, KEY, NONCE));           // id 重复
}

static void test_eviction_and_order(void)
{
    mic_store_init(&s);
    for (uint32_t id = 1; id <= MIC_STORE_FILES + 3; id++) {
        assert(mic_store_begin(&s, id, id, KEY, NONCE));
        push_frames(2);
        assert(mic_store_end(&s, id + 1));
    }
    assert(mic_store_count(&s) == MIC_STORE_FILES);
    assert(!mic_store_get(&s, 1) && !mic_store_get(&s, 3) && mic_store_get(&s, 4));
    sc_file_entry_t list[MIC_STORE_FILES];
    size_t n = mic_store_list(&s, list, MIC_STORE_FILES);
    assert(n == MIC_STORE_FILES);
    for (size_t i = 0; i + 1 < n; i++) assert(list[i].file_id > list[i + 1].file_id);   // 新的在前
    assert(mic_store_list(&s, list, 3) == 3 && list[0].file_id == MIC_STORE_FILES + 3);
}

static void test_read_and_more(void)
{
    uint8_t bufs[6][SC_UNIT_DATA];
    uint8_t lens[6];
    mic_store_init(&s);
    assert(mic_store_begin(&s, 7, 0, KEY, NONCE));
    uint32_t seq = 0;
    assert(mic_store_read(&s, 7, &seq, bufs, lens, 6) == 0);       // 还没有帧
    assert(mic_store_more(&s, 7, seq));                            // live:还会有
    push_frames(4);
    int got = mic_store_read(&s, 7, &seq, bufs, lens, 6);
    assert(got == 4 && seq == 0 && lens[0] == 40 && bufs[3][0] == 3 && bufs[3][100] == 0);
    seq += 4;
    assert(mic_store_read(&s, 99, &seq, bufs, lens, 6) == 0);       // 别的文件
    assert(mic_store_end(&s, 1));
    assert(!mic_store_more(&s, 7, seq));                           // 已结束且读完
    assert(mic_store_more(&s, 7, 2));                              // 还有没读的
    assert(!mic_store_more(&s, 99, 0));

    // 读者落后到环外:自动前移到最旧可读帧
    mic_store_init(&s);
    assert(mic_store_begin(&s, 8, 0, KEY, NONCE));
    push_frames(SC_RING_SLOTS + 50);
    seq = 0;
    got = mic_store_read(&s, 8, &seq, bufs, lens, 6);
    assert(got == 6 && seq == s.ring.first_seq && seq > 0);
}

static void test_rt_start(void)
{
    mic_store_init(&s);
    assert(mic_store_begin(&s, 9, 0, KEY, NONCE));
    // 按键开麦后 Mac 端 App 立即请求 offset 0:从头推(不丢开头的字)。
    push_frames(20);
    assert(mic_store_rt_start(&s, 9, 0) == 0);
    // 请求偏移在最新附近:照旧。
    assert(mic_store_rt_start(&s, 9, 15) == 15);
    // 客户端超前:从当前最新开始等。
    assert(mic_store_rt_start(&s, 9, 500) == 20);
    // 断线重连后"接管":请求 0,但已经过去很久 → 只从最新 200 ms 开始。
    push_frames(MIC_FRAMES_PER_SEC * 10);
    uint32_t newest = s.ring.next_seq;
    assert(mic_store_rt_start(&s, 9, 0) == newest - MIC_RT_BACKLOG_FRAMES);
    // 延迟恰好在容忍范围内:照旧
    assert(mic_store_rt_start(&s, 9, newest - MIC_RT_MAX_LAG_FRAMES) == newest - MIC_RT_MAX_LAG_FRAMES);
    assert(mic_store_rt_start(&s, 9, newest - MIC_RT_MAX_LAG_FRAMES - 1) == newest - MIC_RT_BACKLOG_FRAMES);
    // 不属于环的文件:原样返回
    assert(mic_store_rt_start(&s, 1234, 77) == 77);
}

int main(void)
{
    test_lifecycle();
    test_eviction_and_order();
    test_read_and_more();
    test_rt_start();
    puts("mic_store tests: PASS");
    return 0;
}
