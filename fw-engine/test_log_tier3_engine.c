/*
 * test_log_tier3_engine.c -- エンジンの 3 段階 EXECLOG の検証
 *
 * 参照実装（tools/capacity-verify/test_log_tier3.c、V-4）と同じ
 * 観点を、実装したエンジン自体で確認する：
 *  - ピーク区間は全点詳細、ピーク外正常は集計のみ、
 *    ピーク外異常は上限まで詳細、超過分は欠落として数える
 *  - 集計の整合（詳細（ピーク内＋ピーク外）＋欠落＝異常総数）
 *  - 最初・最後の異常時刻と最大遅延が保持される
 *  - 従来方式（未設定）では全件記録のまま（回帰）
 */
#include "engine.h"
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); failures++; } } while (0)

/* ---- 最小バックエンド ---- */
typedef struct { uint64_t now, served; int active; uint32_t done, len; }
    mbe_t;
static uint64_t mbe_now(void *c) { return ((mbe_t *)c)->now; }
static void mbe_present(void *c, uint16_t r, uint32_t o, uint32_t l)
{ mbe_t * b = (mbe_t *)c; (void)r; (void)o; b->active = 1; b->done = 0; b->len = l; }
static void mbe_clear(void *c) { ((mbe_t *)c)->active = 0; }
static uint64_t mbe_served(void *c) { return ((mbe_t *)c)->served; }
static void mbe_irq(void *c, int l, int v) { (void)c; (void)l; (void)v; }
static void mbe_advance(mbe_t *b, uint64_t dt)
{
    b->now += dt;
    uint32_t n = (uint32_t)(dt / 10u);
    while (n-- > 0 && b->active && b->done < b->len)
    { b->done++; b->served++; }
}

#define N_PEAK_MSG 6
#define N_NORM_MSG 20
#define N_MSG (N_PEAK_MSG + N_NORM_MSG)

static void build_seq(ev_t *evs)
{
    uint32_t e = 0;
    for (uint32_t m = 0; m < N_MSG; m++)
    {
        int peak = m < N_PEAK_MSG;
        ev_t * p = &evs[e++];
        memset(p, 0, sizeof(*p));
        p->ev_id = 10000 + m; p->time_kind = TK_ABS;
        p->action = EV_PRESENT; p->time = (uint64_t)m * 1000u;
        p->region = 0; p->offset = m * 7u; p->length = 7;
        p->generation = 1; p->prov = PROV_GENERATED;
        if (peak) p->flags |= EV_FLAG_PEAK_WINDOW;
        ev_t * w = &evs[e++];
        memset(w, 0, sizeof(*w));
        w->ev_id = 20000 + m; w->time_kind = TK_NONE;
        w->action = EV_WAIT_SERVED; w->cond_val = 7;
        w->prov = PROV_GENERATED;
        if (peak) w->flags |= EV_FLAG_PEAK_WINDOW;
    }
    ev_t * en = &evs[e++];
    memset(en, 0, sizeof(*en));
    en->ev_id = 30000; en->time_kind = TK_ABS; en->action = EV_END;
    en->time = (uint64_t)N_MSG * 1000u; en->prov = PROV_GENERATED;
}

static void run(int tier3, int burst, engine_log_summary_t *sum,
                uint32_t *log_count_out)
{
    static ev_t evs[N_MSG * 2 + 1];
    build_seq(evs);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 10, .events = evs,
          .n_events = N_MSG * 2 + 1 },
    };
    region_desc_t regs[] = {
        { .id = 0, .capacity_words = 100000, .loaded_words = 100000,
          .generation = 1, .owner_seq = -1 },
    };
    mbe_t be; memset(&be, 0, sizeof(be));
    backend_t bk = {0};
    bk.now64 = mbe_now; bk.present_arm = NULL; bk.present = mbe_present;
    bk.present_clear = mbe_clear; bk.served_total = mbe_served;
    bk.irq_set = mbe_irq; bk.ctx = &be;
    engine_t * e = engine_create(&bk, seqs, 1, NULL, 0, regs, 1);
    if (tier3) engine_set_log_tier3(e, 3);   /* 異常詳細の上限＝3 */
    engine_set_timing(e, burst ? 0 : 200, 0);
    engine_start(e, 0);
    int guard = 0;
    while (!engine_all_done(e) && guard++ < 1000000)
    {
        mbe_advance(&be, burst ? 1000 : 10);
        engine_step(e);
    }
    engine_log_summary(e, sum);
    *log_count_out = engine_log_count(e);
}

int main(void)
{
    engine_log_summary_t s;
    uint32_t lc;

    /* ケース1：3段階・正常（全件時間内） */
    run(1, 0, &s, &lc);
    printf("tier3/ontime: total=%u peak_det=%u log=%u abn=%u\n",
           s.total, s.peak_detail_recorded, lc, s.abnormal_total);
    CHECK(s.total == N_MSG * 2 + 1, "total counts all events");
    CHECK(s.abnormal_total == 0, "no abnormals");
    CHECK(s.peak_detail_recorded == N_PEAK_MSG * 2,
          "peak events fully recorded");
    CHECK(lc == N_PEAK_MSG * 2,
          "only peak details stored (non-peak normal = summary only)");

    /* ケース2：3段階・異常バースト（全 PRESENT が遅延） */
    run(1, 1, &s, &lc);
    printf("tier3/burst: total=%u abn=%u det_out=%u det_peak=%u "
           "dropped=%u peak_det=%u log=%u max_delay=%lld\n",
           s.total, s.abnormal_total, s.abnormal_detail_recorded,
           s.abnormal_detail_in_peak, s.abnormal_detail_dropped,
           s.peak_detail_recorded, lc, (long long)s.max_delay);
    CHECK(s.abnormal_total == N_MSG, "all presents late");
    CHECK(s.abnormal_detail_recorded == 3, "abnormal detail capped at 3");
    CHECK(s.abnormal_detail_in_peak == N_PEAK_MSG,
          "peak abnormals fully recorded");
    CHECK(s.abnormal_detail_recorded + s.abnormal_detail_in_peak
          + s.abnormal_detail_dropped == s.abnormal_total,
          "recorded + dropped == abnormal total");
    CHECK(s.abnormal_detail_dropped > 0 && s.detail_overflow,
          "drop is counted and flagged, not hidden");
    CHECK(s.first_abnormal_time <= s.last_abnormal_time &&
          s.max_delay > 0, "first/last abnormal time and max delay kept");
    CHECK(lc == s.peak_detail_recorded + s.abnormal_detail_recorded,
          "stored details match summary");

    /* ケース3：従来方式（回帰） */
    run(0, 0, &s, &lc);
    printf("legacy/ontime: total=%u log=%u\n", s.total, lc);
    CHECK(lc == s.total, "legacy records everything");

    printf("log-tier3-engine: %s (failures=%d)\n",
           failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
