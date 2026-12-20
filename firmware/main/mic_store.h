// main/mic_store.h —— 纯内存的"录音"表 + 正在收音文件的最近帧环形缓冲(纯逻辑,host 可测)。
//
// 本固件把 AI Passport 当成 Mac 的无线麦克风(配合 Mac 端 AI Passport Mic App):音频只需要实时推给 Mac,
// 不需要落盘。D3200 协议仍要求"录音文件"的概念(1A06 新文件 id、1A0E 列表、1A07 传输、
// 1A10 删除),所以这里保留文件元数据,而音频只留最近几秒在 RAM 环形缓冲里:
//   - 常开收音不会写满存储、不磨损闪存、也省掉闪存写入的功耗;
//   - 断线重连后的"接管实时流"直接从最新音频开始,不会把几秒前的旧音频灌给 Mac。
//
// 非线程安全:调用方(mic_core)持锁访问。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sc_proto.h"
#include "sc_ring.h"

#define MIC_STORE_FILES        8u    // 保留的文件元数据条数(满了淘汰最旧的已结束文件)
#define MIC_FRAMES_PER_SEC     50u   // 20 ms/帧
// 实时请求的起点离最新帧超过这么多帧,就视为"接管旧流",改从最新附近开始。
#define MIC_RT_MAX_LAG_FRAMES  (MIC_FRAMES_PER_SEC * 3u / 2u)   // 1.5 s
// 跳到最新附近时保留的回看帧数,给客户端一点缓冲。
#define MIC_RT_BACKLOG_FRAMES  10u                               // 200 ms

typedef struct {
    uint32_t file_id;
    uint32_t start_time;
    uint32_t end_time;
    uint32_t frames;
    uint8_t file_key[32];
    uint8_t nonce[16];
    bool live;                  // 正在收音(或暂停中)
} mic_file_t;

typedef struct {
    mic_file_t files[MIC_STORE_FILES];   // 按创建顺序,files[0] 最旧
    size_t count;
    uint32_t ring_file;                  // 环形缓冲当前属于哪个文件(0 = 无)
    sc_ring_t ring;
} mic_store_t;

void mic_store_init(mic_store_t *s);

// 开始新文件:淘汰最旧的已结束文件腾位置;已有 live 文件时返回 false。
bool mic_store_begin(mic_store_t *s, uint32_t file_id, uint32_t start_time,
                     const uint8_t file_key[32], const uint8_t nonce[16]);
// 追加一帧到 live 文件。没有 live 文件返回 false。
bool mic_store_append(mic_store_t *s, const uint8_t *frame, size_t len);
// 结束 live 文件。没有 live 文件返回 false。
bool mic_store_end(mic_store_t *s, uint32_t end_time);

const mic_file_t *mic_store_get(const mic_store_t *s, uint32_t file_id);
const mic_file_t *mic_store_live(const mic_store_t *s);
size_t mic_store_count(const mic_store_t *s);

// 文件清单,新的在前(1A0E 用)。返回条数。
size_t mic_store_list(const mic_store_t *s, sc_file_entry_t *out, size_t cap);

// 删除已结束的文件;live 文件或不存在返回 false。
bool mic_store_delete(mic_store_t *s, uint32_t file_id);
void mic_store_wipe(mic_store_t *s);

// 实时传输请求从 requested_seq 开始时,实际应从哪一帧开始发。
uint32_t mic_store_rt_start(const mic_store_t *s, uint32_t file_id, uint32_t requested_seq);

// 从 *seq 起读最多 max 帧到 bufs/lens。若 *seq 早于环内最旧帧(读者落后太多),
// 先把 *seq 前移到可读位置。返回读到的帧数;0 = 暂无新帧或该文件音频已不可用。
int mic_store_read(const mic_store_t *s, uint32_t file_id, uint32_t *seq,
                   uint8_t (*bufs)[SC_UNIT_DATA], uint8_t *lens, int max);

// 该文件是否还可能有可读的新帧(live,或环里还有 seq 之后的帧)。
bool mic_store_more(const mic_store_t *s, uint32_t file_id, uint32_t seq);
