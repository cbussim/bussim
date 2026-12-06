/*
 * table_builder.c - イベント表構築の実装
 */
#include "table_builder.h"
#include <string.h>

void tb_init(tb_t * tb, ev_t * ev_buf, uint32_t ev_cap,
             uint16_t * word_buf, uint32_t word_cap)
{
    memset(tb, 0, sizeof(*tb));
    tb->ev_buf = ev_buf;
    tb->ev_cap = ev_cap;
    tb->word_buf = word_buf;
    tb->word_cap = word_cap;
    tb->state = TB_ST_IDLE;
    tb->run_crc_table = 0;
    tb->run_crc_data = 0;
}

static tb_result_t fail(tb_t * tb, tb_result_t r)
{
    tb->state = TB_ST_ERROR;
    tb->last_error = r;
    return r;
}

/* 記述子 idx の区画 [start, start+n) を返す */
static void desc_span(const tb_t * tb, uint32_t idx,
                      uint32_t * start, uint32_t * n)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < idx; i++) s += tb->begin.descs[i].n_events;
    *start = s;
    *n = tb->begin.descs[idx].n_events;
}

static tb_result_t on_begin(tb_t * tb, const uint8_t * p, uint32_t len)
{
    seq_begin_t b;
    if (seq_begin_decode(p, len, &b) != 0) return fail(tb, TB_ERR_FRAME);
    if (b.total_events > tb->ev_cap) return fail(tb, TB_ERR_CAPACITY);
    if (b.total_words > tb->word_cap) return fail(tb, TB_ERR_CAPACITY);
    /* 記述子の合計が総数に一致すること */
    uint32_t sum = 0;
    for (uint16_t i = 0; i < b.n_seqs; i++) sum += b.descs[i].n_events;
    if (sum != b.total_events) return fail(tb, TB_ERR_COUNT);
    /* 領域容量の合計が総語数以上であること */
    uint32_t cap = 0;
    for (uint16_t i = 0; i < b.n_regions; i++) cap += b.regions[i].capacity_words;
    if (cap < b.total_words) return fail(tb, TB_ERR_COUNT);

    tb->begin = b;
    for (uint16_t i = 0; i < b.n_seqs; i++) {
        seq_desc_t * d = &tb->descs[i];
        memset(d, 0, sizeof(*d));
        d->seq_id = b.descs[i].seq_id;
        d->arb_prio = b.descs[i].arb_prio;
        d->n_events = b.descs[i].n_events;
        d->events = NULL;   /* 実行側が tb_seq_events で差す */
        d->budget_max_events = b.descs[i].budget_max_events;
        d->progress_window = b.descs[i].progress_window;
        tb->seq_cursor[i] = 0;
    }
    tb->ev_received = 0;
    tb->words_received = 0;
    tb->run_crc_table = 0;
    tb->run_crc_data = 0;
    tb->state = TB_ST_RECEIVING;
    return TB_OK;
}

static tb_result_t on_data(tb_t * tb, const uint8_t * p, uint32_t len)
{
    if (tb->state != TB_ST_RECEIVING) return fail(tb, TB_ERR_STATE);
    if (len < 7u) return fail(tb, TB_ERR_FRAME);
    uint32_t first = seq_get_u32(p + 1);
    uint32_t count = seq_get_u16(p + 5);
    if (count == 0 || count > SEQ_DATA_MAX_RECS) return fail(tb, TB_ERR_FRAME);
    if (len < 7u + count * SEQ_REC_SIZE) return fail(tb, TB_ERR_FRAME);
    if (first != tb->ev_received) return fail(tb, TB_ERR_ORDER);
    if (first + count > tb->begin.total_events) return fail(tb, TB_ERR_COUNT);

    const uint8_t * recs = p + 7;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t * r = recs + i * SEQ_REC_SIZE;
        uint32_t gidx = first + i;
        /* 区画（記述子）と seq_id の一致 */
        uint32_t di = 0, span_start = 0, span_n = 0;
        for (uint16_t d = 0; d < tb->begin.n_seqs; d++) {
            desc_span(tb, d, &span_start, &span_n);
            if (gidx >= span_start && gidx < span_start + span_n) { di = d; break; }
        }
        if (r[4] != tb->begin.descs[di].seq_id) return fail(tb, TB_ERR_SEQID);
        ev_t ev;
        seq_rec_unpack(r, &ev);
        /* 世代は領域宣言から補う（PRESENT のみ意味を持つ） */
        if (ev.action == EV_PRESENT) {
            for (uint16_t ri = 0; ri < tb->begin.n_regions; ri++) {
                if (tb->begin.regions[ri].region_id == ev.region) {
                    ev.generation = tb->begin.regions[ri].generation;
                    break;
                }
            }
        }
        tb->ev_buf[gidx] = ev;
        tb->seq_cursor[di]++;
    }
    tb->run_crc_table = seq_crc32_update(tb->run_crc_table, recs,
                                         count * SEQ_REC_SIZE);
    tb->ev_received += count;
    return TB_OK;
}

static tb_result_t on_rdata(tb_t * tb, const uint8_t * p, uint32_t len)
{
    if (tb->state != TB_ST_RECEIVING) return fail(tb, TB_ERR_STATE);
    if (len < 9u) return fail(tb, TB_ERR_FRAME);
    uint16_t region = seq_get_u16(p + 1);
    uint32_t first = seq_get_u32(p + 3);
    uint32_t count = seq_get_u16(p + 7);
    if (count == 0 || count > SEQ_RDATA_MAX_WORDS) return fail(tb, TB_ERR_FRAME);
    if (len < 9u + count * 2u) return fail(tb, TB_ERR_FRAME);
    /* 領域の宣言を探す */
    uint32_t base = 0, cap = 0;
    int found = 0;
    for (uint16_t i = 0; i < tb->begin.n_regions; i++) {
        if (tb->begin.regions[i].region_id == region) {
            cap = tb->begin.regions[i].capacity_words;
            found = 1;
            break;
        }
        base += tb->begin.regions[i].capacity_words;
    }
    if (!found) return fail(tb, TB_ERR_FRAME);
    if (first + count > cap) return fail(tb, TB_ERR_CAPACITY);
    /* 語は領域順に連続して届く前提（data CRC は連結順で計算） */
    if (base + first != tb->words_received) return fail(tb, TB_ERR_ORDER);
    const uint8_t * w = p + 9;
    for (uint32_t i = 0; i < count; i++)
        tb->word_buf[base + first + i] = seq_get_u16(w + i * 2u);
    tb->run_crc_data = seq_crc32_update(tb->run_crc_data, w, count * 2u);
    tb->words_received += count;
    return TB_OK;
}

static tb_result_t on_end(tb_t * tb, const uint8_t * p, uint32_t len)
{
    if (tb->state != TB_ST_RECEIVING) return fail(tb, TB_ERR_STATE);
    if (len < 9u) return fail(tb, TB_ERR_FRAME);
    uint32_t ev = seq_get_u32(p + 1);
    uint32_t wd = seq_get_u32(p + 5);
    if (ev != tb->begin.total_events || wd != tb->begin.total_words)
        return fail(tb, TB_ERR_COUNT);
    if (tb->ev_received != tb->begin.total_events ||
        tb->words_received != tb->begin.total_words)
        return fail(tb, TB_ERR_COUNT);
    if (tb->run_crc_table != tb->begin.table_crc32)
        return fail(tb, TB_ERR_TABLECRC);
    if (tb->run_crc_data != tb->begin.data_crc32)
        return fail(tb, TB_ERR_DATACRC);
    tb->state = TB_ST_COMMITTED;
    return TB_COMMITTED;
}

tb_result_t tb_frame(tb_t * tb, const uint8_t * frame, uint32_t frame_len)
{
    if (tb->state == TB_ST_ERROR) return tb->last_error;
    uint8_t type;
    const uint8_t * payload;
    uint32_t plen, consumed;
    if (seq_frame_parse(frame, frame_len, &type, &payload, &plen, &consumed) != SEQ_OK)
        return fail(tb, TB_ERR_FRAME);
    (void)consumed;

    if (type == SEQ_TYPE_START) {
        if (tb->state != TB_ST_COMMITTED) return fail(tb, TB_ERR_STATE);
        if (plen < 8u) return fail(tb, TB_ERR_FRAME);
        if (seq_get_u32(payload) != tb->begin.table_crc32 ||
            seq_get_u32(payload + 4) != tb->begin.data_crc32)
            return fail(tb, TB_ERR_STARTCRC);
        return TB_OK;
    }
    if (type != SEQ_TYPE_SEQ) return fail(tb, TB_ERR_TYPE);
    if (plen < 1u) return fail(tb, TB_ERR_FRAME);
    switch (payload[0]) {
    case SEQ_SUB_BEGIN:
        if (tb->state != TB_ST_IDLE) return fail(tb, TB_ERR_STATE);
        return on_begin(tb, payload, plen);
    case SEQ_SUB_DATA:  return on_data(tb, payload, plen);
    case SEQ_SUB_RDATA: return on_rdata(tb, payload, plen);
    case SEQ_SUB_END:   return on_end(tb, payload, plen);
    default:            return fail(tb, TB_ERR_FRAME);
    }
}

/* ---- アクセサ ---- */

uint32_t tb_seq_count(const tb_t * tb) { return tb->begin.n_seqs; }
const seq_desc_t * tb_descs(const tb_t * tb) { return tb->descs; }

const ev_t * tb_seq_events(const tb_t * tb, uint32_t desc_idx, uint32_t * count)
{
    uint32_t start, n;
    desc_span(tb, desc_idx, &start, &n);
    if (count) *count = n;
    return tb->ev_buf + start;
}

uint32_t tb_region_count(const tb_t * tb) { return tb->begin.n_regions; }

uint16_t tb_region_id(const tb_t * tb, uint32_t idx)
{
    return tb->begin.regions[idx].region_id;
}
uint32_t tb_region_capacity(const tb_t * tb, uint32_t idx)
{
    return tb->begin.regions[idx].capacity_words;
}
uint32_t tb_region_generation(const tb_t * tb, uint32_t idx)
{
    return tb->begin.regions[idx].generation;
}
const uint16_t * tb_region_words(const tb_t * tb, uint32_t idx, uint32_t * loaded)
{
    uint32_t base = 0;
    for (uint32_t i = 0; i < idx; i++)
        base += tb->begin.regions[i].capacity_words;
    if (loaded) {
        uint32_t rem = (tb->words_received > base)
                       ? tb->words_received - base : 0;
        uint32_t cap = tb->begin.regions[idx].capacity_words;
        *loaded = rem < cap ? rem : cap;
    }
    return tb->word_buf + base;
}
