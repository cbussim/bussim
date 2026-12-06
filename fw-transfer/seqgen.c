/*
 * seqgen.c - §6 生成器の実装
 *
 * 配置アルゴリズムは fw-engine/test_scan_large.c の実績版と
 * 厳密に同一（乱数の抽出方法・棄却サンプリング・スイープ
 * 挿入位置・時刻の整数化まで）。標準条件（900件・§6）では
 * 回帰基準 3,037通／6,213イベントを再現する。
 *
 * §6 の内訳：大セクタ225機×4。小ピークは L1/L3 のみに
 * 2か所ずつ（中心 ±11.75°、幅3.5°）、各43機＝大セクタ
 * あたり86機。一様分は小セクタ窓を除いて置く。
 * 機数を変えた場合は小ピーク分を比例配分する。
 *
 * 訂正（2026-11-19、ChatGPT 独立レビューの指摘）：大セクタの
 * 幅は §6 の定義では 45°（中心 ±22.5°、L1 は 8.4375°〜
 * 53.4375°）であり、大セクタの外には実目標を置かない。
 * 旧実装は中心 ±45°（幅90°）に一様分を散布しており、
 * 大セクタ内の密度が半分になり、外側にも漏れていた。
 * 本訂正で標準900の遅延・滞留の回帰値は変わる（件数は不変）。
 */
#include "seqgen.h"
#include <string.h>
#include <stdlib.h>

void seqgen_default_cfg(seqgen_cfg_t * cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->n_targets = 900;
    cfg->replies_per = 6;   /* SPEC-189 §3.2（200 msあたり6回）に拠る。evaluation-data-basis 参照 */
    cfg->words_per_msg = 7;
    cfg->sweep_every = 8;
    cfg->scan_us = 4000000u;
    cfg->spacing_us = 60;
    cfg->sector_period_us = 62500;   /* scan/64 */
    cfg->health_period_us = 500000;
    cfg->seed = 20261113u;
    cfg->dist = SEQGEN_EMS6;
    cfg->flood = 0;
    cfg->flood_cycle_us = 50;
}

/* ---- 決定的乱数（test_scan_large と同一） ---- */
static uint64_t sg_state;
static double sg_rnd(void)
{
    sg_state = sg_state * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(sg_state >> 33) / 2147483648.0;
}

typedef struct { uint64_t t; int sweep; } sg_msg_t;

static int sg_cmp_msg(const void * a, const void * b)
{
    uint64_t x = ((const sg_msg_t *)a)->t, y = ((const sg_msg_t *)b)->t;
    return (x > y) - (x < y);
}

int seqgen_generate(const seqgen_cfg_t * cfg, seqgen_out_t * out)
{
    if (cfg->n_targets == 0 || cfg->words_per_msg == 0 ||
        cfg->replies_per == 0)
        return -1;

    uint32_t max_msgs = cfg->n_targets * cfg->replies_per
                      + cfg->n_targets * cfg->replies_per
                        / (cfg->sweep_every ? cfg->sweep_every : 1u) + 8u;
    sg_msg_t * msgs = (sg_msg_t *)malloc(sizeof(sg_msg_t) * max_msgs);
    if (msgs == NULL) return -2;
    uint32_t n_msgs = 0, replies = 0;
    const uint32_t total_replies = cfg->n_targets * cfg->replies_per;
    sg_state = cfg->seed;

    if (cfg->dist == SEQGEN_UNIFORM) {
        for (uint32_t i = 0; i < cfg->n_targets; i++) {
            double az = sg_rnd() * 360.0;
            uint64_t t0 = (uint64_t)(az * ((double)cfg->scan_us / 360.0));
            for (uint32_t k = 0; k < cfg->replies_per; k++) {
                msgs[n_msgs].t = t0 + (uint64_t)k * cfg->spacing_us;
                msgs[n_msgs].sweep = 0;
                n_msgs++; replies++;
                if (cfg->sweep_every > 0 &&
                    (replies % cfg->sweep_every) == 0u &&
                    replies < total_replies + cfg->sweep_every) {
                    msgs[n_msgs].t = t0 + (uint64_t)k * cfg->spacing_us
                                   + cfg->spacing_us / 2u;
                    msgs[n_msgs].sweep = 1;
                    n_msgs++;
                }
            }
        }
    } else {
        static const double centre[4] =
            { 30.9375, 120.9375, 210.9375, 300.9375 };
        uint32_t per_large = cfg->n_targets / 4u;
        /* 小セクタ1か所あたりの機数（900件で43） */
        uint32_t pk_each = (uint32_t)((43ull * cfg->n_targets) / 900ull);
        for (int s = 0; s < 4; s++) {
            int peaks = (s == 0 || s == 2);   /* L1/L3 のみ */
            double lo = centre[s] - 22.5, hi = centre[s] + 22.5;
            uint32_t cnt = per_large + (s == 0 ? cfg->n_targets - per_large * 4u : 0u);
            for (uint32_t i = 0; i < cnt; i++) {
                double az;
                if (peaks && i < pk_each * 2u) {
                    double sc = centre[s] + ((i < pk_each) ? -11.75 : 11.75);
                    az = sc - 1.75 + sg_rnd() * 3.5;
                } else {
                    do { az = lo + sg_rnd() * (hi - lo); }
                    while (peaks &&
                           ((az > centre[s] - 13.5 && az < centre[s] - 10.0) ||
                            (az > centre[s] + 10.0 && az < centre[s] + 13.5)));
                }
                if (az < 0.0) az += 360.0;
                uint64_t t0 = (uint64_t)(az * ((double)cfg->scan_us / 360.0));
                for (uint32_t k = 0; k < cfg->replies_per; k++) {
                    msgs[n_msgs].t = t0 + (uint64_t)k * cfg->spacing_us;
                    msgs[n_msgs].sweep = 0;
                    n_msgs++; replies++;
                    if (cfg->sweep_every > 0 &&
                        (replies % cfg->sweep_every) == 0u &&
                        replies < total_replies + cfg->sweep_every &&
                        n_msgs < max_msgs) {
                        msgs[n_msgs].t = t0 + (uint64_t)k * cfg->spacing_us
                                       + cfg->spacing_us / 2u;
                        msgs[n_msgs].sweep = 1;
                        n_msgs++;
                    }
                }
            }
        }
    }
    qsort(msgs, n_msgs, sizeof(sg_msg_t), sg_cmp_msg);

    /* フラッド試験：配置（方位・内容・順序）はそのままに、投入時刻だけを
       flood_cycle_us 間隔の連続投入へ付け替える。メッセージ数・語数は
       通常生成と同一であり、結果は通常評価と区別して扱うこと。 */
    if (cfg->flood) {
        uint32_t cyc = cfg->flood_cycle_us ? cfg->flood_cycle_us : 50u;
        for (uint32_t m = 0; m < n_msgs; m++)
            msgs[m].t = (uint64_t)m * cyc;
    }

    uint32_t n_words = n_msgs * cfg->words_per_msg;
    uint32_t n_sect_ev = 64u * 2u + 1u;   /* ON/OFF 対＋END = 129 */
    uint32_t n_heal_ev = cfg->scan_us / cfg->health_period_us + 1u;
    if (out->events_cap < n_msgs * 2u + 1u + n_sect_ev + n_heal_ev ||
        out->words_cap < n_words) {
        free(msgs);
        return -3;
    }

    /* ---- 語列（packet-definition 案A） ---- */
    uint32_t reply_seq = 0, sweep_seq = 0, tx = 0;
    for (uint32_t m = 0; m < n_msgs; m++) {
        uint16_t * w = &out->words[m * cfg->words_per_msg];
        uint16_t kind = msgs[m].sweep ? 0x8u : 0xCu;
        uint32_t kseq = msgs[m].sweep ? (sweep_seq++ & 0xFFFu)
                                      : (reply_seq++ & 0xFFFu);
        w[0] = (uint16_t)((kind << 12) | kseq);
        if (cfg->words_per_msg > 1) w[1] = (uint16_t)(tx & 0xFFFFu);
        if (cfg->words_per_msg > 2) w[2] = (uint16_t)((tx >> 16) & 0xFFFFu);
        for (uint32_t j = 3; j < cfg->words_per_msg; j++)
            w[j] = (uint16_t)(tx + (j - 2u));
        tx++;
    }

    /* ---- イベント列（test_scan_large の構築と厳密に同一） ---- */
    ev_t * ev = out->events;
    uint32_t e = 0;
    for (uint32_t m = 0; m < n_msgs; m++) {
        ev_t * p = &ev[e];
        memset(p, 0, sizeof(*p));
        p->ev_id = 10000u + m;
        p->time_kind = TK_ABS; p->action = EV_PRESENT;
        p->time = msgs[m].t;
        p->region = 0; p->offset = m * cfg->words_per_msg;
        p->length = cfg->words_per_msg; p->generation = 1;
        p->prov = PROV_GENERATED;
        e++;
        ev_t * q = &ev[e];
        memset(q, 0, sizeof(*q));
        q->ev_id = 20000u + m;
        q->time_kind = TK_NONE; q->action = EV_WAIT_SERVED;
        q->cond_val = cfg->words_per_msg;
        q->prov = PROV_GENERATED;
        e++;
    }
    {
        ev_t * p = &ev[e];
        memset(p, 0, sizeof(*p));
        p->ev_id = 30000;
        p->time_kind = TK_ABS; p->action = EV_END;
        p->time = cfg->scan_us;
        p->prov = PROV_GENERATED;
        e++;
    }
    uint32_t feed_end = e;
    for (uint32_t k = 0; k < 64u; k++) {
        ev_t * p = &ev[e];
        memset(p, 0, sizeof(*p));
        p->ev_id = 40000u + k;
        p->time_kind = TK_ABS; p->action = EV_IRQ_SET;
        p->time = (uint64_t)k * cfg->sector_period_us;
        p->aux = 0u | (1u << 8);   /* 線0（セクタ）を立てる */
        p->prov = PROV_GENERATED;
        e++;
        ev_t * q = &ev[e];
        memset(q, 0, sizeof(*q));
        q->ev_id = 41000u + k;
        q->time_kind = TK_ABS; q->action = EV_IRQ_SET;
        q->time = (uint64_t)k * cfg->sector_period_us + 1000u;
        q->aux = 0;                /* パルス幅 1,000µs で落とす */
        q->prov = PROV_GENERATED;
        e++;
    }
    {
        ev_t * p = &ev[e];
        memset(p, 0, sizeof(*p));
        p->ev_id = 42000;
        p->time_kind = TK_ABS; p->action = EV_END;
        p->time = cfg->scan_us;
        p->prov = PROV_GENERATED;
        e++;
    }
    uint32_t sect_end = e;
    for (uint32_t k = 0; (uint64_t)k * cfg->health_period_us < cfg->scan_us; k++) {
        ev_t * p = &ev[e];
        memset(p, 0, sizeof(*p));
        p->ev_id = 50000u + k;
        p->time_kind = TK_ABS; p->action = EV_MARK;
        p->time = (uint64_t)k * cfg->health_period_us;
        p->prov = PROV_GENERATED;
        e++;
    }
    {
        ev_t * p = &ev[e];
        memset(p, 0, sizeof(*p));
        p->ev_id = 51000;
        p->time_kind = TK_ABS; p->action = EV_END;
        p->time = cfg->scan_us;
        p->prov = PROV_GENERATED;
        e++;
    }

    memset(out->descs, 0, sizeof(out->descs));
    out->descs[0].seq_id = 1; out->descs[0].arb_prio = 10;
    out->descs[0].n_events = feed_end;
    out->descs[0].events = out->events;
    out->descs[1].seq_id = 2; out->descs[1].arb_prio = 20;
    out->descs[1].n_events = sect_end - feed_end;
    out->descs[1].events = out->events + feed_end;
    out->descs[2].seq_id = 3; out->descs[2].arb_prio = 5;
    out->descs[2].n_events = e - sect_end;
    out->descs[2].events = out->events + sect_end;

    out->n_events = e;
    out->n_msgs = n_msgs;
    out->n_words = n_words;
    free(msgs);
    return 0;
}
