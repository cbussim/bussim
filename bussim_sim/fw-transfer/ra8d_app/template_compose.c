/*
 * template_compose.c -- テンプレート方式の装置側構成の実装
 */
#include "template_compose.h"
#include "seqwire.h"
#include <string.h>

int template_compose(seq_desc_t * descs, uint32_t * n_descs_io,
                     uint16_t * region0_words, uint32_t region0_loaded,
                     provider_template_t * prov, event_source_t * src_out,
                     uint8_t * skip_bits, uint32_t skip_bits_cap,
                     uint32_t * tier3_cap_out)
{
    uint32_t n = *n_descs_io;
    int feeder = -1, diff = -1;
    for (uint32_t d = 0; d < n; d++)
    {
        if (descs[d].seq_id == 1) feeder = (int)d;
        if (descs[d].seq_id == SEQ_TEMPLATE_DIFF_SEQ_ID) diff = (int)d;
    }
    if (diff < 0) return 0;          /* テンプレート方式ではない */
    if (feeder < 0) return -1;
    if (region0_words == NULL || region0_loaded == 0) return -2;

    const ev_t * fev = descs[feeder].events;
    const ev_t * dev = descs[diff].events;
    if (fev == NULL || dev == NULL) return -2;
    if (descs[feeder].n_events % 2u != 0) return -3;

    /* scan 時刻：feeder・差分以外の列の END の最大時刻 */
    uint64_t scan = 0;
    for (uint32_t d = 0; d < n; d++)
    {
        if ((int)d == feeder || (int)d == diff) continue;
        const ev_t * evs = descs[d].events;
        if (evs == NULL) continue;
        for (uint32_t i = 0; i < descs[d].n_events; i++)
            if (evs[i].action == EV_END && evs[i].time > scan)
                scan = evs[i].time;
    }
    if (scan == 0) return -4;

    /* 語数／メッセージ：feeder の最初の PRESENT から取る */
    uint32_t wpm = 0;
    for (uint32_t i = 0; i < descs[feeder].n_events; i++)
        if (fev[i].action == EV_PRESENT) { wpm = fev[i].length; break; }
    if (wpm == 0) return -5;

    /* 指定機ビットマップ（PRESENT の flags と offset から） */
    uint32_t n_base_msgs = descs[feeder].n_events / 2u;
    if ((n_base_msgs + 7u) / 8u > skip_bits_cap) return -6;
    memset(skip_bits, 0, (n_base_msgs + 7u) / 8u);
    for (uint32_t i = 0; i < descs[feeder].n_events; i++)
    {
        if (fev[i].action != EV_PRESENT) continue;
        if ((fev[i].flags & EV_FLAG_DESIGNATED) == 0) continue;
        uint32_t m = fev[i].offset / wpm;
        if (m < n_base_msgs) skip_bits[m / 8u] |= (uint8_t)(1u << (m % 8u));
    }

    /* ピーク詳細の見込みが上限計算を破綻させないこと */
    uint32_t peak_detail = descs[diff].n_events * 2u;
    if (peak_detail + 256u >= ENGINE_LOG_MAX) return -7;
    *tier3_cap_out = ENGINE_LOG_MAX - peak_detail - 256u;

    provider_template_init(prov, fev, descs[feeder].n_events,
                           dev, descs[diff].n_events,
                           skip_bits, n_base_msgs,
                           region0_words, region0_loaded, wpm, scan);
    provider_template_source(prov, src_out);

    descs[feeder].source = src_out;
    descs[feeder].events = NULL;
    descs[feeder].n_events = 0;

    /* 差分列の記述子を取り除く */
    for (uint32_t d = (uint32_t)diff; d + 1u < n; d++)
        descs[d] = descs[d + 1u];
    *n_descs_io = n - 1u;
    return 1;
}
