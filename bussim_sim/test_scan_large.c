/*
 * test_scan_large.c -- 900件相当・1スキャンのホスト実行試験
 *
 * 目的：EMS Model A §6 の配置（4大セクタ×225機、小セクタピークは
 * L1/L3 の各2か所に43機ずつ）で 900 機＝リプライ 2,700 通＋
 * スイープ 337 通＝3,037 通のイベント列を生成し、fw-engine で
 * 1スキャン（4秒、15 RPM）を実行して、供給・遅延・記録を照合する。
 *
 * 時刻単位は 1カウント＝1 µs。相手（対向機）の読取は
 * 「1通＝50 µs で消化」するモデル（rate=0.14 語/µs）を標準とする。
 *
 * 実行バリエーション：
 *   A 標準：全データを先行ロード、相手は 50 µs/通
 *   B 過負荷：相手が 100 µs/通（競合と期限超過が記録されること）
 *   C 逐次転送：初期ロード 5,000 語、200 ms ごとに 5,000 語ずつ
 *      到着するモデル（欠乏＝UNDERRUN を待って再開すること）
 *
 * これはホスト試験であり、実機のタイミング結果ではない。
 */
#include "engine.h"
#include "backend_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCAN_US        4000000u   /* 4秒 */
#define N_TARGETS      900
#define REPLIES_PER    6   /* SPEC-189 §3.2（200 msあたり6回）に拠る */
#define TOTAL_REPLIES  (N_TARGETS * REPLIES_PER)          /* 5400 */
#define TOTAL_SWEEPS   (TOTAL_REPLIES / 8)                /* 675 */
#define TOTAL_MSGS     (TOTAL_REPLIES + TOTAL_SWEEPS)     /* 6075 */
#define WORDS_PER_MSG  7
#define TOTAL_WORDS    (TOTAL_MSGS * WORDS_PER_MSG)       /* 42525 */

/* ---- 決定的な乱数（LCG、種は固定） ---- */
static uint64_t rng_state;
static double rng_uniform(void)
{
    rng_state = rng_state * 6364136223846793005ull + 1442695040888963407ull;
    return (double) (rng_state >> 33) / 2147483648.0;
}

/* ---- メッセージ列の生成（§6 配置） ---- */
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
        bool peaks = (s == 0 || s == 2);   /* 小セクタは L1/L3 のみ */
        /* 大セクタ幅は §6 定義の 45°（中心 ±22.5°）。
         * 旧 ±45° は 2026-11-19 に訂正（seqgen.c の訂正注記参照） */
        double lo = centre[s] - 22.5, hi = centre[s] + 22.5;
        for (int i = 0; i < 225; i++)
        {
            double az;
            if (peaks && i < 86)
            {
                /* 小セクタ2か所に43機ずつ：中心 ±11.75°、幅3.5° */
                double sc = centre[s] + ((i < 43) ? -11.75 : 11.75);
                az = sc - 1.75 + rng_uniform() * 3.5;
            }
            else
            {
                /* 残りは大セクタ内（小セクタ窓を除く）に一様 */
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

/* ---- イベント列の構築 ---- */
static ev_t mk_ev(uint32_t id, uint8_t tk, uint64_t t, uint8_t action)
{
    ev_t e; memset(&e, 0, sizeof(e));
    e.ev_id = id; e.time_kind = tk; e.time = t; e.action = action;
    e.prov = PROV_GENERATED;
    return e;
}

static void run_case(const char *name, double rate, uint32_t initial_load,
                     bool staged, uint64_t t_limit)
{
    /* フィーダ：PRESENT + WAIT_SERVED の連鎖 */
    static ev_t feeder[TOTAL_MSGS * 2 + 1];
    for (int i = 0; i < TOTAL_MSGS; i++)
    {
        ev_t p = mk_ev(10000 + (uint32_t) i, TK_ABS, msgs[i].t, EV_PRESENT);
        p.region = 0;
        p.offset = (uint32_t) i * WORDS_PER_MSG;
        p.length = WORDS_PER_MSG;
        p.generation = 1;
        feeder[2 * i] = p;
        ev_t w = mk_ev(20000 + (uint32_t) i, TK_NONE, 0, EV_WAIT_SERVED);
        w.cond_val = WORDS_PER_MSG;
        feeder[2 * i + 1] = w;
    }
    feeder[TOTAL_MSGS * 2] = mk_ev(30000, TK_ABS, SCAN_US, EV_END);

    /* セクタ：62.5 ms ごとに IRQ0 を立てる（パルス幅 1 ms） */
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

    /* ヘルスチェック相当：500 ms ごとの MARK */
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
        { .id = 0, .capacity_words = 100000, .loaded_words = initial_load,
          .generation = 1, .owner_seq = -1 },
    };

    host_backend_t hb; host_backend_init(&hb, 32, rate);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 3, NULL, 0, regs, 1);
    if (e == NULL) { printf("%s: engine_create failed\n", name); return; }
    uint32_t verr = engine_validate(e);
    engine_set_timing(e, 200, 2000);   /* late_tol=200µs, arm_lead=2000µs */
    engine_start(e, 0);

    uint32_t loaded = initial_load;
    uint64_t next_stage = 500000;
    int guard = 0;
    while (!engine_all_done(e) && host_backend_now(&hb) < t_limit && guard++ < 2000000)
    {
        host_backend_advance(&hb, 10);
        if (staged && host_backend_now(&hb) >= next_stage && loaded < TOTAL_WORDS)
        {
            loaded += 2000;   /* 到着 4,000語/s ＜ 平均消費 5,315語/s */
            if (loaded > TOTAL_WORDS) loaded = TOTAL_WORDS;
            engine_region_extend_load(e, 0, loaded);
            next_stage += 500000;
        }
        engine_step(e);
    }

    /* 集計：PRESENT の結果と遅延 */
    uint32_t n_ok = 0, n_late = 0, n_cont = 0, n_under = 0, n_other = 0;
    int64_t max_delay = 0;
    for (uint32_t i = 0; i < engine_log_count(e); i++)
    {
        const exec_log_t *l = engine_log(e, i);
        if (l->action == EV_PRESENT)
        {
            if (l->delay > max_delay) max_delay = l->delay;
            switch (l->result)
            {
            case RES_OK: n_ok++; break;
            case RES_LATE: n_late++; break;
            case RES_CONTENTION: n_cont++; break;
            default: n_other++; break;
            }
        }
        if (l->result == RES_DATA_UNDERRUN) n_under++;
    }
    printf("case %s: validate=%u done=%d end_t=%llu presents ok=%u late=%u "
           "contention=%u other=%u underrun=%u max_delay=%lld served=%llu "
           "armed=%d log=%u\n",
           name, verr, engine_all_done(e),
           (unsigned long long) host_backend_now(&hb),
           n_ok, n_late, n_cont, n_other, n_under, (long long) max_delay,
           (unsigned long long) hb.served, hb.arm_count,
           engine_log_count(e));

    /* 集計（全件。詳細記録の上限 8,192 件を超えても保持される） */
    engine_log_summary_t sm;
    engine_log_summary(e, &sm);
    printf("case %s summary: total=%u abnormal=%u max_delay=%lld "
           "detail_peak=%u detail_abn=%u dropped=%u\n",
           name, sm.total, sm.abnormal_total,
           (long long) sm.max_delay,
           sm.peak_detail_recorded, sm.abnormal_detail_recorded,
           sm.abnormal_detail_dropped);
}

/* ---- 最悪条件（既設FIFO容量算定：1機20通）の生成と実行 ----
 * 900件 × 20通 = 18,000通。各機の方位（§6配置の第1リプライ時刻）に
 * 20通を 60µs 間隔で連ねる。イベント表が常駐上限に収まるかは
 * 件数とバイト数で別途評価し、ここでは機能実行のみを確認する。 */
#define W_MSGS_PER   20
#define W_TOTAL_MSGS (N_TARGETS * W_MSGS_PER)              /* 18000 */
#define W_TOTAL_WORDS (W_TOTAL_MSGS * WORDS_PER_MSG)       /* 126000 */
static msg_t w_msgs[W_TOTAL_MSGS];

static void gen_worst(void)
{
    int n = 0;
    for (int i = 0; i < TOTAL_MSGS; i++)
    {
        /* §6配置のリプライメッセージの時刻を機の代表方位に使う。
         * 元列はリプライ2,700＋スイープ337。リプライだけ拾う代わりに、
         * 先頭から等間隔に900点を代表時刻として使う（配置の偏りは保持）。 */
        if (i % 3 == 0 && n < N_TARGETS)
        {
            uint64_t t0 = msgs[i].t;
            for (int k = 0; k < W_MSGS_PER; k++)
            {
                w_msgs[n * W_MSGS_PER + k].t = t0 + (uint64_t) k * 60;
                w_msgs[n * W_MSGS_PER + k].is_sweep = 0;
            }
            n++;
        }
    }
}

static void run_worst(void)
{
    static ev_t feeder[W_TOTAL_MSGS * 2 + 1];
    for (int i = 0; i < W_TOTAL_MSGS; i++)
    {
        ev_t p = mk_ev(10000 + (uint32_t) i, TK_ABS, w_msgs[i].t, EV_PRESENT);
        p.region = 0; p.offset = (uint32_t) i * WORDS_PER_MSG;
        p.length = WORDS_PER_MSG; p.generation = 1;
        feeder[2 * i] = p;
        ev_t w = mk_ev(20000 + (uint32_t) i, TK_NONE, 0, EV_WAIT_SERVED);
        w.cond_val = WORDS_PER_MSG;
        feeder[2 * i + 1] = w;
    }
    feeder[W_TOTAL_MSGS * 2] = mk_ev(30000, TK_ABS, SCAN_US, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 10, .events = feeder, .n_events = W_TOTAL_MSGS * 2 + 1 },
    };
    region_desc_t regs[] = {
        { .id = 0, .capacity_words = 200000, .loaded_words = W_TOTAL_WORDS,
          .generation = 1, .owner_seq = -1 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.14);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, regs, 1);
    if (e == NULL) { printf("case W-worst: engine_create failed\n"); return; }
    uint32_t verr = engine_validate(e);
    engine_set_timing(e, 200, 2000);
    engine_start(e, 0);
    int guard = 0;
    while (!engine_all_done(e) && host_backend_now(&hb) < SCAN_US + 4000000 &&
           guard++ < 4000000)
    {
        host_backend_advance(&hb, 10);
        engine_step(e);
    }
    uint32_t n_ok = 0, n_late = 0, n_other = 0;
    int64_t max_delay = 0;
    for (uint32_t i = 0; i < engine_log_count(e); i++)
    {
        const exec_log_t *l = engine_log(e, i);
        if (l->action == EV_PRESENT)
        {
            if (l->delay > max_delay) max_delay = l->delay;
            if (l->result == RES_OK) n_ok++;
            else if (l->result == RES_LATE) n_late++;
            else n_other++;
        }
    }
    printf("case W-worst20: validate=%u done=%d presents ok=%u late=%u "
           "other=%u max_delay=%lld served=%llu\n",
           verr, engine_all_done(e), n_ok, n_late, n_other,
           (long long) max_delay, (unsigned long long) hb.served);
}

static void print_inventory(void)
{
    size_t evb = sizeof(ev_t);
    uint32_t feeder = TOTAL_MSGS * 2 + 1;
    uint32_t sector = 64 * 2 + 1;
    uint32_t health = 9;
    uint32_t total = feeder + sector + health;
    uint32_t w_feeder = W_TOTAL_MSGS * 2 + 1;
    uint32_t w_total = w_feeder + sector + health;
    printf("inventory: sizeof(ev_t)=%zu B, sizeof(exec_log_t)=%zu B\n",
           evb, sizeof(exec_log_t));
    printf("inventory EMS900: events feeder=%u sector=%u health=%u total=%u "
           "(resident cap 4096: %s), table=%u B, data=%u B (%u words)\n",
           feeder, sector, health, total,
           total <= 4096 ? "FITS" : "EXCEEDS",
           (unsigned) (total * evb), TOTAL_WORDS * 2u, TOTAL_WORDS);
    printf("inventory WORST20 (900x20msg): events feeder=%u total=%u, "
           "table=%u B, data=%u B (%u words)\n",
           w_feeder, w_total, (unsigned) (w_total * evb),
           W_TOTAL_WORDS * 2u, W_TOTAL_WORDS);
}

int main(void)
{
    gen_messages();
    qsort(msgs, TOTAL_MSGS, sizeof(msg_t), cmp_msg);
    printf("large-scan host run: msgs=%d (replies+sweeps), words=%d, "
           "scan=%u us, placement=EMS-A sec.6 seed=20261113\n",
           n_msgs, TOTAL_WORDS, SCAN_US);
    print_inventory();
    run_case("A-standard", 0.14, TOTAL_WORDS, false, SCAN_US + 1000000);
    run_case("B-overload", 0.07, TOTAL_WORDS, false, SCAN_US + 4000000);
    run_case("C-staged", 0.14, 3000, true, SCAN_US + 4000000);
    gen_worst();
    qsort(w_msgs, W_TOTAL_MSGS, sizeof(msg_t), cmp_msg);
    run_worst();
    return 0;
}
