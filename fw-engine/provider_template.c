/*
 * provider_template.c -- テンプレート繰り返し供給元
 * 規則は provider_template.h の冒頭コメントの通り。
 */
#include "provider_template.h"
#include <string.h>

#define PTX_HEAD 100000u

static int pt_skipped(const provider_template_t *p, uint32_t msg_idx)
{
    if (msg_idx >= p->n_base_msgs) return 0;
    return (p->skip_bits[msg_idx / 8u] >> (msg_idx % 8u)) & 1u;
}

/* 語バッファの全メッセージの tx に delta を加え、w1..w6 を
 * 導出し直す。メッセージは words_per_msg 語の等間隔で並ぶ。 */
static void pt_apply_head_delta(provider_template_t *p, int32_t delta)
{
    if (delta == 0 || p->words_per_msg < 3u) return;
    uint32_t n_msgs = p->n_words / p->words_per_msg;
    for (uint32_t m = 0; m < n_msgs; m++)
    {
        uint16_t * w = &p->words[m * p->words_per_msg];
        uint32_t tx = (uint32_t)w[1] | ((uint32_t)w[2] << 16);
        tx = (uint32_t)((int32_t)tx + delta);
        w[1] = (uint16_t)(tx & 0xFFFFu);
        w[2] = (uint16_t)((tx >> 16) & 0xFFFFu);
        for (uint32_t j = 3; j < p->words_per_msg; j++)
            w[j] = (uint16_t)(tx + (j - 2u));
    }
}

static void pt_goto_quadrant(provider_template_t *p, int q)
{
    int target_head = q + 1;
    int32_t delta = (int32_t)(target_head - p->head_applied)
                  * (int32_t)PTX_HEAD;
    pt_apply_head_delta(p, delta);
    p->head_applied = target_head;
    p->quadrant = q;
    p->bi = 0;
    p->di = 0;
}

static void pt_reset(void *ctx)
{
    provider_template_t *p = (provider_template_t *)ctx;
    /* 頭を保持形（0）へ巻き戻してから象限 0 へ */
    pt_apply_head_delta(p, -(int32_t)p->head_applied * (int32_t)PTX_HEAD);
    p->head_applied = 0;
    p->end_sent = 0;
    /* 対の途中（PRESENT 供給後・WAIT 供給前）で停止されても、
     * 残っている後半を次回実行へ持ち越さない */
    p->wait_pending = 0;
    p->wait_from_diff = 0;
    pt_goto_quadrant(p, 0);
}

static evsrc_status_t pt_next(void *ctx, ev_t *ev)
{
    provider_template_t *p = (provider_template_t *)ctx;

    /* 対の後半（WAIT）が残っていれば、先にそれを出す。
     * マージの比較は PRESENT（対の先頭）同士でのみ行う。 */
    if (p->wait_pending)
    {
        const ev_t * src = p->wait_from_diff
            ? &p->diff_events[p->di++] : &p->base_events[p->bi++];
        *ev = *src;
        if (p->wait_from_diff) ev->flags |= EV_FLAG_PEAK_WINDOW;
        p->wait_pending = 0;
        return EVSRC_READY;
    }

    for (;;)
    {
        if (p->quadrant >= 4)
        {
            if (!p->end_sent)
            {
                memset(ev, 0, sizeof(*ev));
                ev->ev_id = 30000;
                ev->time_kind = TK_ABS;
                ev->action = EV_END;
                ev->time = p->scan_us;
                ev->prov = PROV_GENERATED;
                p->end_sent = 1;
                return EVSRC_READY;
            }
            return EVSRC_END;
        }

        int peak = (p->quadrant % 2 == 0);

        /* ベース側の読み飛ばし（ピーク象限の指定機）：
         * PRESENT の offset からメッセージ番号を得て、
         * 対の WAIT と一緒に飛ばす。 */
        while (p->bi < p->n_base_events)
        {
            const ev_t * b = &p->base_events[p->bi];
            if (peak && b->action == EV_PRESENT &&
                pt_skipped(p, b->offset / p->words_per_msg))
            { p->bi += 2; continue; }
            break;
        }

        const ev_t * b = (p->bi < p->n_base_events)
                       ? &p->base_events[p->bi] : NULL;
        const ev_t * d = (peak && p->di < p->n_diff_events)
                       ? &p->diff_events[p->di] : NULL;

        if (b == NULL && d == NULL)
        {
            if (p->quadrant >= 3) p->quadrant = 4;
            else pt_goto_quadrant(p, p->quadrant + 1);
            continue;
        }

        int take_diff = 0;
        if (d != NULL)
        {
            if (b == NULL) take_diff = 1;
            else if (d->time < b->time) take_diff = 1;
        }

        const ev_t * src;
        if (take_diff) { src = d; p->di++; }
        else           { src = b; p->bi++; }

        *ev = *src;
        if (ev->time_kind == TK_ABS)
            ev->time += (uint64_t)p->quadrant * p->quadrant_us;
        if (take_diff) ev->flags |= EV_FLAG_PEAK_WINDOW;
        p->wait_pending = 1;
        p->wait_from_diff = take_diff;
        return EVSRC_READY;
    }
}

void provider_template_init(provider_template_t *p,
                            const ev_t *base_events, uint32_t n_base_events,
                            const ev_t *diff_events, uint32_t n_diff_events,
                            const uint8_t *skip_bits, uint32_t n_base_msgs,
                            uint16_t *words, uint32_t n_words,
                            uint32_t words_per_msg,
                            uint64_t scan_us)
{
    memset(p, 0, sizeof(*p));
    p->base_events = base_events; p->n_base_events = n_base_events;
    p->diff_events = diff_events; p->n_diff_events = n_diff_events;
    p->skip_bits = skip_bits; p->n_base_msgs = n_base_msgs;
    p->words = words; p->n_words = n_words;
    p->words_per_msg = words_per_msg;
    p->scan_us = scan_us;
    p->quadrant_us = scan_us / 4u;
    p->quadrant = 0;
    p->head_applied = 0;
}

void provider_template_source(provider_template_t *p, event_source_t *src_out)
{
    src_out->next = pt_next;
    src_out->reset = pt_reset;
    src_out->ctx = p;
}
