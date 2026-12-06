/*
 * late_analysis.c -- ケースA（標準）の期限超過の原因分離
 *
 * test_scan_large.c のケースAと同一条件（シード20261113、相手は
 * 50 µs/通、late_tol=200 µs）で実行し、遅延が 200 µs を超えた
 * PRESENT について次を出力する：
 *   予定時刻・実行時刻・遅延、セクタ番号、方位、種別（通常/スイープ）
 *   直前メッセージの PRESENT 実行時刻と供給完了（WAIT_SERVED）時刻
 *   遅延の内訳：
 *     読取待ち = max(0, 直前の供給完了時刻 − この予定時刻)
 *                …予定時刻の時点で相手が直前分をまだ読んでいた分
 *     調停残差 = 実行時刻 − max(予定時刻, 直前の供給完了時刻)
 *                …供給完了後にエンジンが開始するまでの分
 *                （調停・ステップ粒度・他シーケンスの割り込み）
 * これはホスト上のモデル解析であり、実機の結果ではない。
 */
#include "engine.h"
#include "backend_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCAN_US        4000000u
#define N_TARGETS      900
#define REPLIES_PER    6   /* SPEC-189 §3.2 に拠る（test_scan_large と揃える） */
#define TOTAL_REPLIES  (N_TARGETS * REPLIES_PER)
#define TOTAL_MSGS     (TOTAL_REPLIES + TOTAL_REPLIES / 8)   /* 6075 */
#define WORDS_PER_MSG  7
#define TOTAL_WORDS    (TOTAL_MSGS * WORDS_PER_MSG)

static uint64_t rng_state;
static double rng_uniform(void)
{
    rng_state = rng_state * 6364136223846793005ull + 1442695040888963407ull;
    return (double) (rng_state >> 33) / 2147483648.0;
}

typedef struct { uint64_t t; int is_sweep; } msg_t;
static msg_t msgs[TOTAL_MSGS];
static int n_msgs;

static void gen_messages(void)
{
    static const double centre[4] = { 30.9375, 120.9375, 210.9375, 300.9375 };
    rng_state = 20261113ull;
    n_msgs = 0;
    int replies = 0;
    for (int s = 0; s < 4; s++)
    {
        bool peaks = (s == 0 || s == 2);
        /* 大セクタ幅は §6 定義の 45°（中心 ±22.5°）。
         * 旧 ±45° は 2026-11-19 に訂正（seqgen.c の訂正注記参照）。
         * 本ファイルは 38b4482 の追跡漏れとして同日に追随訂正 */
        double lo = centre[s] - 22.5, hi = centre[s] + 22.5;
        for (int i = 0; i < 225; i++)
        {
            double az;
            if (peaks && i < 86)
            {
                double sc = centre[s] + ((i < 43) ? -11.75 : 11.75);
                az = sc - 1.75 + rng_uniform() * 3.5;
            }
            else
            {
                do { az = lo + rng_uniform() * (hi - lo); }
                while (peaks &&
                       ((az > centre[s] - 13.5 && az < centre[s] - 10.0) ||
                        (az > centre[s] + 10.0 && az < centre[s] + 13.5)));
            }
            if (az < 0.0) az += 360.0;   /* 念のための負値ガード */
            uint64_t t0 = (uint64_t) (az * (SCAN_US / 360.0));
            for (int k = 0; k < REPLIES_PER; k++)
            {
                msgs[n_msgs].t = t0 + (uint64_t) k * 60;
                msgs[n_msgs].is_sweep = 0;
                n_msgs++;
                replies++;
                if (replies % 8 == 0 && replies < TOTAL_REPLIES + 8 &&
                    n_msgs < TOTAL_MSGS)
                {
                    msgs[n_msgs].t = t0 + (uint64_t) k * 60 + 30;
                    msgs[n_msgs].is_sweep = 1;
                    n_msgs++;
                }
            }
        }
    }
}

static int cmp_msg(const void *a, const void *b)
{
    uint64_t x = ((const msg_t *) a)->t, y = ((const msg_t *) b)->t;
    return (x > y) - (x < y);
}

static ev_t mk_ev(uint32_t id, uint8_t tk, uint64_t t, uint8_t action)
{
    ev_t e; memset(&e, 0, sizeof(e));
    e.ev_id = id; e.time_kind = tk; e.time = t; e.action = action;
    e.prov = PROV_GENERATED;
    return e;
}

/* ログから ev_id の実行記録を引く */
static const exec_log_t *find_log(engine_t *e, uint32_t ev_id)
{
    for (uint32_t i = 0; i < engine_log_count(e); i++)
    {
        const exec_log_t *l = engine_log(e, i);
        if (l->ev_id == ev_id) return l;
    }
    return NULL;
}

int main(void)
{
    gen_messages();
    qsort(msgs, TOTAL_MSGS, sizeof(msg_t), cmp_msg);

    static ev_t feeder[TOTAL_MSGS * 2 + 1];
    for (int i = 0; i < TOTAL_MSGS; i++)
    {
        ev_t p = mk_ev(10000 + (uint32_t) i, TK_ABS, msgs[i].t, EV_PRESENT);
        p.region = 0; p.offset = (uint32_t) i * WORDS_PER_MSG;
        p.length = WORDS_PER_MSG; p.generation = 1;
        feeder[2 * i] = p;
        ev_t w = mk_ev(20000 + (uint32_t) i, TK_NONE, 0, EV_WAIT_SERVED);
        w.cond_val = WORDS_PER_MSG;
        feeder[2 * i + 1] = w;
    }
    feeder[TOTAL_MSGS * 2] = mk_ev(30000, TK_ABS, SCAN_US, EV_END);

    static ev_t sector[64 * 2 + 1];
    for (int k = 0; k < 64; k++)
    {
        ev_t on = mk_ev(40000 + (uint32_t) k, TK_ABS, (uint64_t) k * 62500, EV_IRQ_SET);
        on.aux = 0 | (1u << 8);
        sector[2 * k] = on;
        ev_t off = mk_ev(41000 + (uint32_t) k, TK_ABS, (uint64_t) k * 62500 + 1000, EV_IRQ_SET);
        off.aux = 0;
        sector[2 * k + 1] = off;
    }
    sector[128] = mk_ev(42000, TK_ABS, SCAN_US, EV_END);

    static ev_t health[9];
    for (int k = 0; k < 8; k++)
        health[k] = mk_ev(50000 + (uint32_t) k, TK_ABS, (uint64_t) k * 500000, EV_MARK);
    health[8] = mk_ev(51000, TK_ABS, SCAN_US, EV_END);

    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 10, .events = feeder, .n_events = TOTAL_MSGS * 2 + 1 },
        { .seq_id = 2, .arb_prio = 20, .events = sector, .n_events = 129 },
        { .seq_id = 3, .arb_prio = 5,  .events = health, .n_events = 9 },
    };
    region_desc_t regs[] = {
        { .id = 0, .capacity_words = 100000, .loaded_words = TOTAL_WORDS,
          .generation = 1, .owner_seq = -1 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.14);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 3, NULL, 0, regs, 1);
    if (e == NULL) { printf("engine_create failed\n"); return 1; }
    engine_set_timing(e, 200, 2000);
    engine_start(e, 0);
    int guard = 0;
    while (!engine_all_done(e) && host_backend_now(&hb) < SCAN_US + 1000000 &&
           guard++ < 2000000)
    {
        host_backend_advance(&hb, 10);
        engine_step(e);
    }

    printf("late analysis (case A, tol=200us): done=%d\n", engine_all_done(e));
    int n_late = 0;
    for (int i = 0; i < TOTAL_MSGS; i++)
    {
        const exec_log_t *p = find_log(e, 10000 + (uint32_t) i);
        if (p == NULL || p->delay <= 200) continue;
        n_late++;
        const exec_log_t *pp = (i > 0) ? find_log(e, 10000 + (uint32_t) (i - 1)) : NULL;
        const exec_log_t *pw = (i > 0) ? find_log(e, 20000 + (uint32_t) (i - 1)) : NULL;
        uint64_t prev_done = pw ? pw->executed : 0;
        uint64_t wait_read = 0;
        if (pw && prev_done > p->scheduled) wait_read = prev_done - p->scheduled;
        uint64_t base = p->scheduled > prev_done ? p->scheduled : prev_done;
        uint64_t residual = p->executed - base;
        printf("LATE #%d msg=%d %s sched=%llu exec=%llu delay=%lld "
               "sector=%llu az=%.2f prev_sched=%llu prev_exec=%llu "
               "prev_served_done=%llu prev_read=%lld arrival_gap=%lld "
               "wait_read=%llu arb_residual=%llu\n",
               n_late, i, msgs[i].is_sweep ? "SWEEP" : "REPLY",
               (unsigned long long) p->scheduled,
               (unsigned long long) p->executed,
               (long long) p->delay,
               (unsigned long long) (p->scheduled / 62500),
               (double) p->scheduled * 360.0 / SCAN_US,
               pp ? (unsigned long long) pp->scheduled : 0,
               pp ? (unsigned long long) pp->executed : 0,
               (unsigned long long) prev_done,
               pp && pw ? (long long) ((int64_t) pw->executed - (int64_t) pp->executed) : 0,
               pp ? (long long) ((int64_t) p->scheduled - (int64_t) pp->scheduled) : 0,
               (unsigned long long) wait_read,
               (unsigned long long) residual);
    }
    printf("total late(>200us) = %d\n", n_late);
    return 0;
}
