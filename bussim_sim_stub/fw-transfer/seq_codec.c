/*
 * seq_codec.c - v0.5 フレーム符号化／復号の実装
 */
#include "seq_codec.h"
#include <string.h>

/* ================= CRC ================= */

uint32_t seq_crc32_update(uint32_t crc, const uint8_t * data, uint32_t len)
{
    crc = ~crc;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++)
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
    }
    return ~crc;
}

uint32_t seq_crc32(const uint8_t * data, uint32_t len)
{
    return seq_crc32_update(0, data, len);
}

uint16_t seq_crc16(const uint8_t * data, uint32_t len)
{
    uint16_t crc = 0xFFFFu;
    for (uint32_t i = 0; i < len; i++) {
        crc = (uint16_t)(crc ^ ((uint16_t)data[i] << 8));
        for (int k = 0; k < 8; k++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
    }
    return crc;
}

/* ================= LE ================= */

void seq_put_u16(uint8_t * p, uint16_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
void seq_put_u32(uint8_t * p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
void seq_put_u64(uint8_t * p, uint64_t v)
{
    for (int i = 0; i < 8; i++) { p[i] = (uint8_t)v; v >>= 8; }
}
uint16_t seq_get_u16(const uint8_t * p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
uint32_t seq_get_u32(const uint8_t * p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint64_t seq_get_u64(const uint8_t * p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

/* ================= フレーム ================= */

uint32_t seq_frame_build(uint8_t * out, uint32_t out_cap,
                         uint8_t type, const uint8_t * payload, uint32_t plen)
{
    if (plen > SEQ_MAX_PAYLOAD) return 0;
    if (out_cap < plen + SEQ_FRAME_OVERHEAD) return 0;
    out[0] = SEQ_SYNC0; out[1] = SEQ_SYNC1; out[2] = type;
    seq_put_u16(out + 3, (uint16_t)plen);
    if (plen > 0) memcpy(out + 5, payload, plen);
    uint16_t crc = seq_crc16(out + 2, 3 + plen);
    seq_put_u16(out + 5 + plen, crc);
    return plen + SEQ_FRAME_OVERHEAD;
}

int seq_frame_parse(const uint8_t * buf, uint32_t len,
                    uint8_t * type_out, const uint8_t ** payload_out,
                    uint32_t * plen_out, uint32_t * consumed_out)
{
    if (len < SEQ_FRAME_OVERHEAD) return SEQ_ERR_SHORT;
    if (buf[0] != SEQ_SYNC0 || buf[1] != SEQ_SYNC1) return SEQ_ERR_SYNC;
    uint32_t plen = seq_get_u16(buf + 3);
    if (plen > SEQ_MAX_PAYLOAD) return SEQ_ERR_LENGTH;
    if (len < plen + SEQ_FRAME_OVERHEAD) return SEQ_ERR_SHORT;
    uint16_t want = seq_get_u16(buf + 5 + plen);
    uint16_t got  = seq_crc16(buf + 2, 3 + plen);
    if (want != got) return SEQ_ERR_CRC;
    if (type_out)    *type_out = buf[2];
    if (payload_out) *payload_out = buf + 5;
    if (plen_out)    *plen_out = plen;
    if (consumed_out) *consumed_out = plen + SEQ_FRAME_OVERHEAD;
    return SEQ_OK;
}

/* ================= レコード ================= */

void seq_rec_pack(const ev_t * ev, uint8_t seq_id, uint8_t out[SEQ_REC_SIZE])
{
    memset(out, 0, SEQ_REC_SIZE);
    seq_put_u32(out + 0,  ev->ev_id);
    out[4] = seq_id;
    out[5] = ev->time_kind;
    out[6] = ev->action;
    out[7] = ev->cond;
    seq_put_u64(out + 8,  (uint64_t)ev->time);
    seq_put_u16(out + 16, ev->region);
    out[18] = ev->prov;
    out[19] = (uint8_t)ev->flags;   /* 拡張：イベント属性（従来は予約） */
    seq_put_u32(out + 20, ev->offset);
    seq_put_u32(out + 24, ev->length);
    seq_put_u32(out + 28, ev->target);
    seq_put_u32(out + 32, ev->aux);
    seq_put_u32(out + 36, ev->src_ref);
    seq_put_u64(out + 40, ev->cond_val);
}

void seq_rec_unpack(const uint8_t in[SEQ_REC_SIZE], ev_t * ev)
{
    memset(ev, 0, sizeof(*ev));
    ev->ev_id     = seq_get_u32(in + 0);
    /* in[4] の seq_id は ev_t に保持先がなく、区画照合専用 */
    ev->time_kind = in[5];
    ev->action    = in[6];
    ev->cond      = in[7];
    ev->time      = seq_get_u64(in + 8);
    ev->region    = seq_get_u16(in + 16);
    ev->prov      = in[18];
    ev->flags     = in[19];   /* 旧送信側は 0 を書く（予約領域だった） */
    ev->offset    = seq_get_u32(in + 20);
    ev->length    = seq_get_u32(in + 24);
    ev->target    = seq_get_u32(in + 28);
    ev->aux       = seq_get_u32(in + 32);
    ev->src_ref   = seq_get_u32(in + 36);
    ev->cond_val  = seq_get_u64(in + 40);
    ev->generation = 0;   /* 構築側が領域の世代で補う */
}

void seq_logrec_pack(const exec_log_t * lg, uint8_t out[SEQ_LOGREC_SIZE])
{
    memset(out, 0, SEQ_LOGREC_SIZE);
    seq_put_u32(out + 0,  lg->ev_id);
    out[4] = lg->seq_id;
    out[5] = lg->action;
    out[6] = lg->result;
    out[7] = lg->prov;
    seq_put_u64(out + 8,  lg->scheduled);
    seq_put_u64(out + 16, lg->executed);
    seq_put_u64(out + 24, (uint64_t)lg->delay);
    seq_put_u32(out + 32, lg->src_ref);
    out[36] = lg->flags;   /* 拡張：記録フラグ（従来は 0 埋めの領域） */
}

void seq_logrec_unpack(const uint8_t in[SEQ_LOGREC_SIZE], exec_log_t * lg)
{
    memset(lg, 0, sizeof(*lg));
    lg->ev_id     = seq_get_u32(in + 0);
    lg->seq_id    = in[4];
    lg->action    = in[5];
    lg->result    = in[6];
    lg->prov      = in[7];
    lg->scheduled = seq_get_u64(in + 8);
    lg->executed  = seq_get_u64(in + 16);
    lg->delay     = (int64_t)seq_get_u64(in + 24);
    lg->src_ref   = seq_get_u32(in + 32);
    lg->flags     = in[36];
}

/* ================= SEQ_BEGIN ================= */
/* ペイロード： sub1 | total_events u32 | total_words u32 |
 * n_seqs u16 | n_regions u16 | table_crc32 u32 | data_crc32 u32 |
 * 記述子×n（seq_id u8, arb u8, n_events u32, budget u64, window u32 = 18B）|
 * 領域×n（region u16, capacity u32, generation u32 = 10B）            */

#define BEGIN_FIXED 21u
#define BEGIN_DESC  18u
#define BEGIN_REG   10u

uint32_t seq_begin_encode(const seq_begin_t * b, uint8_t * out, uint32_t cap)
{
    uint32_t need = BEGIN_FIXED + BEGIN_DESC * b->n_seqs
                              + BEGIN_REG * b->n_regions;
    if (cap < need) return 0;
    uint8_t * p = out;
    *p++ = SEQ_SUB_BEGIN;
    seq_put_u32(p, b->total_events); p += 4;
    seq_put_u32(p, b->total_words);  p += 4;
    seq_put_u16(p, b->n_seqs);       p += 2;
    seq_put_u16(p, b->n_regions);    p += 2;
    seq_put_u32(p, b->table_crc32);  p += 4;
    seq_put_u32(p, b->data_crc32);   p += 4;
    for (uint16_t i = 0; i < b->n_seqs; i++) {
        const seq_wire_desc_t * d = &b->descs[i];
        *p++ = d->seq_id;
        *p++ = d->arb_prio;
        seq_put_u32(p, d->n_events);         p += 4;
        seq_put_u64(p, d->budget_max_events); p += 8;
        seq_put_u32(p, d->progress_window);  p += 4;
    }
    for (uint16_t i = 0; i < b->n_regions; i++) {
        const seq_wire_region_t * r = &b->regions[i];
        seq_put_u16(p, r->region_id);      p += 2;
        seq_put_u32(p, r->capacity_words); p += 4;
        seq_put_u32(p, r->generation);     p += 4;
    }
    return need;
}

int seq_begin_decode(const uint8_t * p, uint32_t len, seq_begin_t * b)
{
    if (len < BEGIN_FIXED || p[0] != SEQ_SUB_BEGIN) return -1;
    memset(b, 0, sizeof(*b));
    b->total_events = seq_get_u32(p + 1);
    b->total_words  = seq_get_u32(p + 5);
    b->n_seqs       = seq_get_u16(p + 9);
    b->n_regions    = seq_get_u16(p + 11);
    b->table_crc32  = seq_get_u32(p + 13);
    b->data_crc32   = seq_get_u32(p + 17);
    if (b->n_seqs > SEQ_MAX_SEQS || b->n_regions > SEQ_MAX_REGIONS) return -1;
    uint32_t need = BEGIN_FIXED + BEGIN_DESC * b->n_seqs
                                + BEGIN_REG * b->n_regions;
    if (len < need) return -1;
    const uint8_t * q = p + BEGIN_FIXED;
    for (uint16_t i = 0; i < b->n_seqs; i++) {
        seq_wire_desc_t * d = &b->descs[i];
        d->seq_id = q[0];
        d->arb_prio = q[1];
        d->n_events = seq_get_u32(q + 2);
        d->budget_max_events = seq_get_u64(q + 6);
        d->progress_window = seq_get_u32(q + 14);
        q += BEGIN_DESC;
    }
    for (uint16_t i = 0; i < b->n_regions; i++) {
        seq_wire_region_t * r = &b->regions[i];
        r->region_id = seq_get_u16(q);
        r->capacity_words = seq_get_u32(q + 2);
        r->generation = seq_get_u32(q + 6);
        q += BEGIN_REG;
    }
    return 0;
}

void seq_logsum_pack(const engine_log_summary_t * sm, int tier3_mode,
                     uint8_t out[SEQ_LOGSUM_SIZE])
{
    memset(out, 0, SEQ_LOGSUM_SIZE);
    seq_put_u32(out + 0,  sm->total);
    seq_put_u32(out + 4,  sm->abnormal_total);
    seq_put_u64(out + 8,  (uint64_t)sm->max_delay);
    seq_put_u64(out + 16, sm->max_delay_time);
    seq_put_u64(out + 24, sm->first_abnormal_time);
    seq_put_u64(out + 32, sm->last_abnormal_time);
    seq_put_u32(out + 40, sm->max_delay_ev_id);
    seq_put_u32(out + 44, sm->abnormal_detail_recorded);
    seq_put_u32(out + 48, sm->abnormal_detail_in_peak);
    seq_put_u32(out + 52, sm->abnormal_detail_dropped);
    seq_put_u32(out + 56, sm->peak_detail_recorded);
    for (uint32_t i = 0; i < 10u; i++)
        seq_put_u32(out + 60 + i * 4u, sm->per_result[i]);
    for (uint32_t i = 0; i < 10u; i++)
        seq_put_u32(out + 100 + i * 4u, sm->abnormal_per_result[i]);
    uint8_t fl = 0;
    if (sm->detail_overflow) fl |= SEQ_LOGSUM_FLAG_OVERFLOW;
    if (tier3_mode)          fl |= SEQ_LOGSUM_FLAG_TIER3;
    out[140] = fl;
}

void seq_logsum_unpack(const uint8_t in[SEQ_LOGSUM_SIZE],
                       engine_log_summary_t * sm, int * tier3_mode)
{
    memset(sm, 0, sizeof(*sm));
    sm->total            = seq_get_u32(in + 0);
    sm->abnormal_total   = seq_get_u32(in + 4);
    sm->max_delay        = (int64_t)seq_get_u64(in + 8);
    sm->max_delay_time   = seq_get_u64(in + 16);
    sm->first_abnormal_time = seq_get_u64(in + 24);
    sm->last_abnormal_time  = seq_get_u64(in + 32);
    sm->max_delay_ev_id  = seq_get_u32(in + 40);
    sm->abnormal_detail_recorded = seq_get_u32(in + 44);
    sm->abnormal_detail_in_peak  = seq_get_u32(in + 48);
    sm->abnormal_detail_dropped  = seq_get_u32(in + 52);
    sm->peak_detail_recorded     = seq_get_u32(in + 56);
    for (uint32_t i = 0; i < 10u; i++)
        sm->per_result[i] = seq_get_u32(in + 60 + i * 4u);
    for (uint32_t i = 0; i < 10u; i++)
        sm->abnormal_per_result[i] = seq_get_u32(in + 100 + i * 4u);
    sm->detail_overflow = (in[140] & SEQ_LOGSUM_FLAG_OVERFLOW) != 0;
    if (tier3_mode)
        *tier3_mode = (in[140] & SEQ_LOGSUM_FLAG_TIER3) != 0;
}
