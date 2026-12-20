// main/mic_store.c —— 纯内存录音表与实时帧缓冲(纯逻辑)。
#include "mic_store.h"

#include <string.h>

void mic_store_init(mic_store_t *s)
{
    memset(s, 0, sizeof(*s));
    sc_ring_reset(&s->ring, 0);
}

static mic_file_t *find(mic_store_t *s, uint32_t file_id)
{
    for (size_t i = 0; i < s->count; i++) {
        if (s->files[i].file_id == file_id) return &s->files[i];
    }
    return NULL;
}

const mic_file_t *mic_store_get(const mic_store_t *s, uint32_t file_id)
{
    return find((mic_store_t *)s, file_id);
}

const mic_file_t *mic_store_live(const mic_store_t *s)
{
    for (size_t i = 0; i < s->count; i++) {
        if (s->files[i].live) return &s->files[i];
    }
    return NULL;
}

size_t mic_store_count(const mic_store_t *s)
{
    return s->count;
}

static void remove_at(mic_store_t *s, size_t i)
{
    if (s->files[i].file_id == s->ring_file) {
        s->ring_file = 0;
        sc_ring_reset(&s->ring, 0);
    }
    memmove(&s->files[i], &s->files[i + 1], (s->count - i - 1) * sizeof(mic_file_t));
    s->count--;
    memset(&s->files[s->count], 0, sizeof(mic_file_t));
}

bool mic_store_begin(mic_store_t *s, uint32_t file_id, uint32_t start_time,
                     const uint8_t file_key[32], const uint8_t nonce[16])
{
    if (file_id == 0 || mic_store_live(s) || find(s, file_id)) return false;
    if (s->count == MIC_STORE_FILES) remove_at(s, 0);   // 最旧的一条(此时必为已结束)
    mic_file_t *f = &s->files[s->count++];
    memset(f, 0, sizeof(*f));
    f->file_id = file_id;
    f->start_time = start_time;
    f->end_time = start_time;
    memcpy(f->file_key, file_key, 32);
    memcpy(f->nonce, nonce, 16);
    f->live = true;
    s->ring_file = file_id;
    sc_ring_reset(&s->ring, 0);
    return true;
}

bool mic_store_append(mic_store_t *s, const uint8_t *frame, size_t len)
{
    mic_file_t *f = (mic_file_t *)mic_store_live(s);
    if (!f || f->file_id != s->ring_file) return false;
    sc_ring_push(&s->ring, frame, len);
    f->frames++;
    return true;
}

bool mic_store_end(mic_store_t *s, uint32_t end_time)
{
    mic_file_t *f = (mic_file_t *)mic_store_live(s);
    if (!f) return false;
    f->live = false;
    f->end_time = end_time < f->start_time ? f->start_time : end_time;
    return true;
}

size_t mic_store_list(const mic_store_t *s, sc_file_entry_t *out, size_t cap)
{
    size_t n = 0;
    for (size_t i = s->count; i > 0 && n < cap; i--) {
        const mic_file_t *f = &s->files[i - 1];
        out[n].file_id = f->file_id;
        out[n].end_time = f->end_time;
        out[n].size = f->frames * SC_UNIT_DATA;
        n++;
    }
    return n;
}

bool mic_store_delete(mic_store_t *s, uint32_t file_id)
{
    for (size_t i = 0; i < s->count; i++) {
        if (s->files[i].file_id != file_id) continue;
        if (s->files[i].live) return false;
        remove_at(s, i);
        return true;
    }
    return false;
}

void mic_store_wipe(mic_store_t *s)
{
    mic_store_init(s);
}

uint32_t mic_store_rt_start(const mic_store_t *s, uint32_t file_id, uint32_t requested_seq)
{
    if (file_id != s->ring_file || file_id == 0) return requested_seq;
    const sc_ring_t *r = &s->ring;
    uint32_t newest = r->next_seq;
    if (requested_seq >= r->first_seq && requested_seq <= newest &&
        newest - requested_seq <= MIC_RT_MAX_LAG_FRAMES) {
        return requested_seq;
    }
    if (requested_seq > newest) return newest;      // 客户端超前:从当前位置等新帧
    uint32_t start = newest > MIC_RT_BACKLOG_FRAMES ? newest - MIC_RT_BACKLOG_FRAMES : 0;
    return start < r->first_seq ? r->first_seq : start;
}

int mic_store_read(const mic_store_t *s, uint32_t file_id, uint32_t *seq,
                   uint8_t (*bufs)[SC_UNIT_DATA], uint8_t *lens, int max)
{
    if (file_id == 0 || file_id != s->ring_file || max <= 0) return 0;
    const sc_ring_t *r = &s->ring;
    if (*seq < r->first_seq) *seq = r->first_seq;
    int n = 0;
    while (n < max && sc_ring_get(r, *seq + (uint32_t)n, bufs[n], &lens[n])) {
        if (lens[n] < SC_UNIT_DATA) memset(bufs[n] + lens[n], 0, SC_UNIT_DATA - lens[n]);
        n++;
    }
    return n;
}

bool mic_store_more(const mic_store_t *s, uint32_t file_id, uint32_t seq)
{
    const mic_file_t *f = mic_store_get(s, file_id);
    if (!f) return false;
    if (f->live) return true;
    if (file_id != s->ring_file) return false;
    return seq < s->ring.next_seq;
}
