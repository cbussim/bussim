/*
 * seq_sender.c - 送信側フレーム列生成の実装
 *
 * 中核は seq_send_spans（区間列の汎用形）。seq_send_all は
 * 従来の seqgen_out_t（3 記述子）を区間列に読み替えて呼ぶため、
 * 送出バイト列は従来と同一になる。seq_send_template は
 * テンプレート方式（ベース＋差分＋セクタ＋健全性の 4 区間）。
 */
#include "seq_sender.h"
#include <string.h>

#define FRAME_BUF (SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD)

static int emit(seq_sink_t sink, void * ctx, uint8_t * fbuf,
                uint8_t type, const uint8_t * payload, uint32_t plen)
{
    uint32_t n = seq_frame_build(fbuf, FRAME_BUF, type, payload, plen);
    if (n == 0) return -1;
    return sink(ctx, fbuf, n);
}

int seq_send_spans(seq_sink_t sink, void * ctx,
                   const seq_span_t * spans, uint32_t n_spans,
                   const uint16_t * words, uint32_t n_words,
                   uint32_t * table_crc_out, uint32_t * data_crc_out)
{
    static uint8_t fbuf[FRAME_BUF];
    static uint8_t payload[SEQ_MAX_PAYLOAD];
    static uint8_t recs[SEQ_DATA_MAX_RECS * SEQ_REC_SIZE];

    if (n_spans == 0 || n_spans > SEQ_MAX_SEQS) return -4;
    uint32_t total_events = 0;
    for (uint32_t d = 0; d < n_spans; d++) total_events += spans[d].n_events;

    /* ---- CRC32（表： ワイヤレコード列／データ: 語バイト列） ---- */
    uint32_t tcrc = 0;
    for (uint32_t d = 0; d < n_spans; d++) {
        for (uint32_t i = 0; i < spans[d].n_events; i++) {
            uint8_t rec[SEQ_REC_SIZE];
            seq_rec_pack(&spans[d].events[i], spans[d].seq_id, rec);
            tcrc = seq_crc32_update(tcrc, rec, SEQ_REC_SIZE);
        }
    }
    uint32_t dcrc = 0;
    {
        uint8_t wb[1024];
        uint32_t done = 0;
        while (done < n_words) {
            uint32_t chunk = n_words - done;
            if (chunk > 512u) chunk = 512u;
            for (uint32_t i = 0; i < chunk; i++)
                seq_put_u16(wb + i * 2u, words[done + i]);
            dcrc = seq_crc32_update(dcrc, wb, chunk * 2u);
            done += chunk;
        }
    }
    if (table_crc_out) *table_crc_out = tcrc;
    if (data_crc_out) *data_crc_out = dcrc;

    /* ---- SEQ_BEGIN ---- */
    seq_begin_t b;
    memset(&b, 0, sizeof(b));
    b.total_events = total_events;
    b.total_words = n_words;
    b.table_crc32 = tcrc;
    b.data_crc32 = dcrc;
    b.n_seqs = (uint16_t)n_spans;
    b.n_regions = 1;
    for (uint32_t i = 0; i < n_spans; i++) {
        b.descs[i].seq_id = spans[i].seq_id;
        b.descs[i].arb_prio = spans[i].arb_prio;
        b.descs[i].n_events = spans[i].n_events;
        b.descs[i].budget_max_events = spans[i].budget_max_events;
        b.descs[i].progress_window = spans[i].progress_window;
    }
    b.regions[0].region_id = 0;
    b.regions[0].capacity_words = n_words;
    b.regions[0].generation = 1;
    uint32_t blen = seq_begin_encode(&b, payload, sizeof(payload));
    if (blen == 0) return -2;
    if (emit(sink, ctx, fbuf, SEQ_TYPE_SEQ, payload, blen) != 0) return -3;

    /* ---- SEQ_DATA（区間をまたいで全体を連番で送る） ---- */
    uint32_t idx = 0;
    uint32_t sd = 0, si = 0;   /* 区間カーソル */
    while (idx < total_events) {
        uint32_t cnt = total_events - idx;
        if (cnt > SEQ_DATA_MAX_RECS) cnt = SEQ_DATA_MAX_RECS;
        for (uint32_t i = 0; i < cnt; i++) {
            while (si >= spans[sd].n_events) { sd++; si = 0; }
            seq_rec_pack(&spans[sd].events[si], spans[sd].seq_id,
                         recs + i * SEQ_REC_SIZE);
            si++;
        }
        payload[0] = SEQ_SUB_DATA;
        seq_put_u32(payload + 1, idx);
        seq_put_u16(payload + 5, (uint16_t)cnt);
        memcpy(payload + 7, recs, cnt * SEQ_REC_SIZE);
        if (emit(sink, ctx, fbuf, SEQ_TYPE_SEQ, payload,
                 7u + cnt * SEQ_REC_SIZE) != 0)
            return -3;
        idx += cnt;
    }

    /* ---- SEQ_RDATA ---- */
    uint32_t widx = 0;
    while (widx < n_words) {
        uint32_t cnt = n_words - widx;
        if (cnt > SEQ_RDATA_MAX_WORDS) cnt = SEQ_RDATA_MAX_WORDS;
        payload[0] = SEQ_SUB_RDATA;
        seq_put_u16(payload + 1, 0);
        seq_put_u32(payload + 3, widx);
        seq_put_u16(payload + 7, (uint16_t)cnt);
        for (uint32_t i = 0; i < cnt; i++)
            seq_put_u16(payload + 9 + i * 2u, words[widx + i]);
        if (emit(sink, ctx, fbuf, SEQ_TYPE_SEQ, payload,
                 9u + cnt * 2u) != 0)
            return -3;
        widx += cnt;
    }

    /* ---- SEQ_END ---- */
    payload[0] = SEQ_SUB_END;
    seq_put_u32(payload + 1, total_events);
    seq_put_u32(payload + 5, n_words);
    if (emit(sink, ctx, fbuf, SEQ_TYPE_SEQ, payload, 9u) != 0) return -3;

    /* ---- START（確定 CRC の提示。受信側が照合する） ---- */
    seq_put_u32(payload + 0, tcrc);
    seq_put_u32(payload + 4, dcrc);
    if (emit(sink, ctx, fbuf, SEQ_TYPE_START, payload, 8u) != 0) return -3;

    return 0;
}

int seq_send_all(seq_sink_t sink, void * ctx, const seqgen_out_t * gen,
                 uint32_t * table_crc_out, uint32_t * data_crc_out)
{
    seq_span_t spans[3];
    uint32_t base = 0;
    for (int d = 0; d < 3; d++) {
        spans[d].seq_id = gen->descs[d].seq_id;
        spans[d].arb_prio = gen->descs[d].arb_prio;
        spans[d].events = &gen->events[base];
        spans[d].n_events = gen->descs[d].n_events;
        spans[d].budget_max_events = gen->descs[d].budget_max_events;
        spans[d].progress_window = gen->descs[d].progress_window;
        base += gen->descs[d].n_events;
    }
    return seq_send_spans(sink, ctx, spans, 3, gen->words, gen->n_words,
                          table_crc_out, data_crc_out);
}

int seq_send_template(seq_sink_t sink, void * ctx,
                      const seqgen_template_out_t * gen,
                      uint32_t * table_crc_out, uint32_t * data_crc_out)
{
    const seq_span_t spans[4] = {
        { .seq_id = 1, .arb_prio = 10,
          .events = gen->base_events, .n_events = gen->n_base_events,
          .budget_max_events = 0, .progress_window = 0 },
        { .seq_id = SEQ_TEMPLATE_DIFF_SEQ_ID, .arb_prio = 0,
          .events = gen->diff_events, .n_events = gen->n_diff_events,
          .budget_max_events = 0, .progress_window = 0 },
        { .seq_id = 2, .arb_prio = 20,
          .events = gen->sector_events, .n_events = gen->n_sector_events,
          .budget_max_events = 0, .progress_window = 0 },
        { .seq_id = 3, .arb_prio = 5,
          .events = gen->health_events, .n_events = gen->n_health_events,
          .budget_max_events = 0, .progress_window = 0 },
    };
    return seq_send_spans(sink, ctx, spans, 4, gen->words, gen->n_words,
                          table_crc_out, data_crc_out);
}
