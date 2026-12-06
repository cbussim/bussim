/*
 * seqgen_template.c -- テンプレート方式シナリオの構成的生成
 * 定義と規則は seqgen_template.h の冒頭コメントの通り。
 * 配置の乱数・棄却サンプリング・時刻の整数化は seqgen.c と
 * 同じ流儀（LCG、中心 ±22.5° の大セクタ、小セクタ窓の除外）。
 */
#include "seqgen_template.h"
#include <string.h>
#include <stdlib.h>

#define DIFF_TX_BASE 50000u     /* 差分ブロックの tx 起点 */
#define QUAD_TX_HEAD 100000u    /* 象限の頭（(q+1) 倍を提示時に加える） */

static uint64_t tg_state;
static double tg_rnd(void)
{
    tg_state = tg_state * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(tg_state >> 33) / 2147483648.0;
}

/* 1 メッセージの生成途中形 */
typedef struct
{
    uint64_t t;         /* quadrant 内の局所時刻 */
    int sweep;
    int designated;     /* 指定機（差し替え対象）のメッセージか */
    uint32_t tx;        /* ブロック内の通し番号（保持形） */
} tmsg_t;

static int tmsg_cmp(const void * a, const void * b)
{
    uint64_t x = ((const tmsg_t *)a)->t, y = ((const tmsg_t *)b)->t;
    return (x > y) - (x < y);
}

/* 1 ブロック分のメッセージ列を作る。
 * peak_block=0：ベース（225 機、窓を避けて配置）
 * peak_block=1：差分（指定機 86 機を窓内に配置）
 * 戻り値：メッセージ数。 */
static uint32_t build_block(const seqgen_cfg_t *cfg, int peak_block,
                            tmsg_t *msgs, uint32_t cap, uint32_t tx_base)
{
    const double centre = 30.9375;    /* L1 の中心（quadrant 局所） */
    const double lo = centre - 22.5, hi = centre + 22.5;
    const uint32_t per_large = cfg->n_targets / 4u;                 /* 225 */
    const uint32_t pk_each = (uint32_t)((43ull * cfg->n_targets) / 900ull);
    const uint32_t n_tgt = peak_block ? pk_each * 2u : per_large;
    uint32_t n = 0, replies = 0;
    const uint32_t total_replies = n_tgt * cfg->replies_per;

    for (uint32_t i = 0; i < n_tgt; i++)
    {
        double az;
        if (peak_block)
        {
            double sc = centre + ((i < pk_each) ? -11.75 : 11.75);
            az = sc - 1.75 + tg_rnd() * 3.5;
        }
        else
        {
            /* ベースは全機とも小セクタ窓の方位範囲を避ける */
            do { az = lo + tg_rnd() * (hi - lo); }
            while ((az > centre - 13.5 && az < centre - 10.0) ||
                   (az > centre + 10.0 && az < centre + 13.5));
        }
        uint64_t t0 = (uint64_t)(az * ((double)cfg->scan_us / 360.0));
        for (uint32_t k = 0; k < cfg->replies_per; k++)
        {
            if (n >= cap) return n;
            msgs[n].t = t0 + (uint64_t)k * cfg->spacing_us;
            msgs[n].sweep = 0;
            msgs[n].designated = (!peak_block && i < pk_each * 2u) ? 1 : 0;
            n++; replies++;
            if (cfg->sweep_every > 0 &&
                (replies % cfg->sweep_every) == 0u &&
                replies < total_replies && n < cap)
            {
                msgs[n].t = t0 + (uint64_t)k * cfg->spacing_us
                          + cfg->spacing_us / 2u;
                msgs[n].sweep = 1;
                msgs[n].designated = msgs[n - 1].designated;
                n++;
            }
        }
    }
    qsort(msgs, n, sizeof(tmsg_t), tmsg_cmp);
    for (uint32_t m = 0; m < n; m++) msgs[m].tx = tx_base + m;
    return n;
}

/* メッセージ列 → 語列（案A パターン、tx から導出）とイベント列。
 * word_base は連結語バッファ内のブロック開始位置（語）。
 * ev_id は id_base + メッセージ番号、WAIT は +10000。 */
static void emit_block(const seqgen_cfg_t *cfg, const tmsg_t *msgs, uint32_t n,
                       uint16_t *words, uint32_t word_base,
                       ev_t *events, uint32_t id_base)
{
    uint32_t reply_seq = 0, sweep_seq = 0;
    for (uint32_t m = 0; m < n; m++)
    {
        uint16_t * w = &words[word_base + m * cfg->words_per_msg];
        uint16_t kind = msgs[m].sweep ? 0x8u : 0xCu;
        uint32_t kseq = msgs[m].sweep ? (sweep_seq++ & 0xFFFu)
                                      : (reply_seq++ & 0xFFFu);
        uint32_t tx = msgs[m].tx;
        w[0] = (uint16_t)((kind << 12) | kseq);
        if (cfg->words_per_msg > 1) w[1] = (uint16_t)(tx & 0xFFFFu);
        if (cfg->words_per_msg > 2) w[2] = (uint16_t)((tx >> 16) & 0xFFFFu);
        for (uint32_t j = 3; j < cfg->words_per_msg; j++)
            w[j] = (uint16_t)(tx + (j - 2u));

        ev_t * p = &events[2 * m];
        memset(p, 0, sizeof(*p));
        p->ev_id = id_base + m;
        p->time_kind = TK_ABS; p->action = EV_PRESENT;
        p->time = msgs[m].t;
        p->region = 0; p->offset = word_base + m * cfg->words_per_msg;
        p->length = cfg->words_per_msg; p->generation = 1;
        p->prov = PROV_GENERATED;
        if (msgs[m].designated) p->flags |= EV_FLAG_DESIGNATED;
        ev_t * q = &events[2 * m + 1];
        memset(q, 0, sizeof(*q));
        q->ev_id = id_base + 10000u + m;
        q->time_kind = TK_NONE; q->action = EV_WAIT_SERVED;
        q->cond_val = cfg->words_per_msg;
        q->prov = PROV_GENERATED;
        if (msgs[m].designated) q->flags |= EV_FLAG_DESIGNATED;
    }
}

/* 提示形の語：保持形をコピーし、tx に象限の頭を加えて
 * w1..w6 だけを導出し直す（w0 は保持形のまま）。
 * 実機プロバイダの書き替えと同一の演算。 */
static void presented_words(const seqgen_cfg_t *cfg, const uint16_t *stored,
                            uint32_t tx_stored, int quadrant, uint16_t *w)
{
    uint32_t tx = tx_stored + (uint32_t)(quadrant + 1) * QUAD_TX_HEAD;
    for (uint32_t j = 0; j < cfg->words_per_msg; j++) w[j] = stored[j];
    if (cfg->words_per_msg > 1) w[1] = (uint16_t)(tx & 0xFFFFu);
    if (cfg->words_per_msg > 2) w[2] = (uint16_t)((tx >> 16) & 0xFFFFu);
    for (uint32_t j = 3; j < cfg->words_per_msg; j++)
        w[j] = (uint16_t)(tx + (j - 2u));
}

int seqgen_template_msg_skipped(const seqgen_template_out_t *out,
                                uint32_t base_msg_idx)
{
    if (base_msg_idx >= out->n_base_msgs) return 0;
    return (out->skip_bits[base_msg_idx / 8u] >> (base_msg_idx % 8u)) & 1u;
}

int seqgen_template_generate(const seqgen_cfg_t *cfg,
                             seqgen_template_out_t *out,
                             uint32_t events_cap, uint32_t words_cap)
{
    if (cfg->n_targets == 0 || cfg->words_per_msg == 0 ||
        cfg->replies_per == 0 || cfg->dist == SEQGEN_UNIFORM)
        return -1;
    tg_state = cfg->seed;

    /* ---- ブロック生成（メッセージ形） ---- */
    uint32_t max_msgs = cfg->n_targets * cfg->replies_per * 2u + 64u;
    tmsg_t * base_msgs = (tmsg_t *)malloc(sizeof(tmsg_t) * max_msgs);
    tmsg_t * diff_msgs = (tmsg_t *)malloc(sizeof(tmsg_t) * max_msgs);
    if (base_msgs == NULL || diff_msgs == NULL)
    { free(base_msgs); free(diff_msgs); return -2; }
    uint32_t n_base = build_block(cfg, 0, base_msgs, max_msgs, 0);
    uint32_t n_diff = build_block(cfg, 1, diff_msgs, max_msgs, DIFF_TX_BASE);

    /* 配列ごとの所要（events_cap / words_cap は各配列の容量） */
    uint32_t wpm = cfg->words_per_msg;
    if (events_cap < 2u * n_base || events_cap < 2u * n_diff ||
        events_cap < 8u * (n_base + n_diff) + 1u ||
        words_cap < (n_base + n_diff) * wpm ||
        words_cap < 4u * (n_base + n_diff) * wpm)
    { free(base_msgs); free(diff_msgs); return -3; }

    /* ---- 保持形 ---- */
    ev_t * ev = out->base_events;
    uint16_t * wd = out->words;
    emit_block(cfg, base_msgs, n_base, wd, 0, ev, 10000u);
    out->n_base_events = 2u * n_base;
    out->base_words = n_base * cfg->words_per_msg;
    emit_block(cfg, diff_msgs, n_diff, wd, out->base_words,
               out->diff_events, 15000u);
    out->n_diff_events = 2u * n_diff;
    out->n_words = (n_base + n_diff) * cfg->words_per_msg;
    out->n_base_msgs = n_base;
    memset(out->skip_bits, 0, (n_base + 7u) / 8u);
    for (uint32_t m = 0; m < n_base; m++)
        if (base_msgs[m].designated)
            out->skip_bits[m / 8u] |= (uint8_t)(1u << (m % 8u));

    /* ---- セクタ／健全性（seqgen と同一構成） ---- */
    {
        ev_t * s = out->sector_events;
        uint32_t e = 0;
        for (uint32_t k = 0; k < 64u; k++)
        {
            ev_t * p = &s[e++]; memset(p, 0, sizeof(*p));
            p->ev_id = 40000u + k; p->time_kind = TK_ABS;
            p->action = EV_IRQ_SET; p->time = (uint64_t)k * cfg->sector_period_us;
            p->aux = 0u | (1u << 8); p->prov = PROV_GENERATED;
            ev_t * q = &s[e++]; memset(q, 0, sizeof(*q));
            q->ev_id = 41000u + k; q->time_kind = TK_ABS;
            q->action = EV_IRQ_SET;
            q->time = (uint64_t)k * cfg->sector_period_us + 1000u;
            q->aux = 0; q->prov = PROV_GENERATED;
        }
        ev_t * p = &s[e++]; memset(p, 0, sizeof(*p));
        p->ev_id = 42000; p->time_kind = TK_ABS; p->action = EV_END;
        p->time = cfg->scan_us; p->prov = PROV_GENERATED;
        out->n_sector_events = e;

        ev_t * h = out->health_events;
        e = 0;
        for (uint32_t k = 0; (uint64_t)k * cfg->health_period_us < cfg->scan_us; k++)
        {
            ev_t * m2 = &h[e++]; memset(m2, 0, sizeof(*m2));
            m2->ev_id = 50000u + k; m2->time_kind = TK_ABS;
            m2->action = EV_MARK; m2->time = (uint64_t)k * cfg->health_period_us;
            m2->prov = PROV_GENERATED;
        }
        ev_t * pe = &h[e++]; memset(pe, 0, sizeof(*pe));
        pe->ev_id = 51000; pe->time_kind = TK_ABS; pe->action = EV_END;
        pe->time = cfg->scan_us; pe->prov = PROV_GENERATED;
        out->n_health_events = e;
    }

    /* ---- 正本形：4 象限への展開 ----
     * 象限ごとに、ベース（ピーク象限では指定機を除く）と差分
     * （ピーク象限のみ）を時刻順にマージする。同値時刻はベースを
     * 先にする。提示語は presented_words で導出する。 */
    {
        ev_t * ce = out->canon_events;
        uint16_t * cw = out->canon_words;
        uint32_t e = 0, w = 0, total_msgs = 0;
        for (int q = 0; q < 4; q++)
        {
            int peak = (q % 2 == 0);
            uint32_t bi = 0, di = 0;
            while (bi < n_base || (peak && di < n_diff))
            {
                int take_diff = 0;
                if (peak && di < n_diff)
                {
                    if (bi >= n_base) take_diff = 1;
                    else if (diff_msgs[di].t < base_msgs[bi].t) take_diff = 1;
                }
                const tmsg_t * mm;
                uint32_t stored_off;
                if (take_diff)
                {
                    mm = &diff_msgs[di++];
                    stored_off = out->base_words
                               + (di - 1u) * cfg->words_per_msg;
                }
                else
                {
                    mm = &base_msgs[bi++];
                    if (peak && mm->designated) continue;
                    stored_off = (bi - 1u) * cfg->words_per_msg;
                }
                presented_words(cfg, &wd[stored_off], mm->tx, q, &cw[w]);
                ev_t * p = &ce[e];
                memset(p, 0, sizeof(*p));
                p->ev_id = take_diff ? 15000u + (di - 1u) : 10000u + (bi - 1u);
                p->time_kind = TK_ABS; p->action = EV_PRESENT;
                p->time = mm->t + (uint64_t)q * (cfg->scan_us / 4u);
                p->region = 0;
                p->offset = w;      /* 正本語列内の位置（提示順） */
                p->length = cfg->words_per_msg; p->generation = 1;
                p->prov = PROV_GENERATED;
                if (take_diff) p->flags |= EV_FLAG_PEAK_WINDOW;
                e++;
                ev_t * wt = &ce[e];
                memset(wt, 0, sizeof(*wt));
                wt->ev_id = p->ev_id + 10000u;
                wt->time_kind = TK_NONE; wt->action = EV_WAIT_SERVED;
                wt->cond_val = cfg->words_per_msg;
                wt->prov = PROV_GENERATED;
                if (take_diff) wt->flags |= EV_FLAG_PEAK_WINDOW;
                e++;
                w += cfg->words_per_msg;
                total_msgs++;
            }
        }
        ev_t * p = &ce[e]; memset(p, 0, sizeof(*p));
        p->ev_id = 30000; p->time_kind = TK_ABS; p->action = EV_END;
        p->time = cfg->scan_us; p->prov = PROV_GENERATED;
        e++;
        out->n_canon_events = e;
        out->n_canon_words = w;
        out->n_msgs_total = total_msgs;
    }

    free(base_msgs);
    free(diff_msgs);
    return 0;
}
