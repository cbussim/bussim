/* test_log_tier3.c — EXECLOG 3 段階記録の異常バースト模擬（V-4）
 *
 * 提案する記録ロジック（実機へ入れる前の参照実装）をホストで模擬し、
 * 次を確認する：
 *  - ピーク区間は全点詳細記録、ピーク外正常は集計のみ、
 *    ピーク外異常は詳細枠（上限つき）に記録する
 *  - 詳細枠を超過しても、異常総数・種別別件数・最大遅延・
 *    最初と最後の異常時刻・欠落件数が保持される
 *  - 記録バッファを超える書き込みがない（カナリアで確認）
 *  - 集計の整合（記録＋欠落＝総数）が常に成り立つ
 * 記録関数は戻り値で実行を止めない（受動的）設計とし、
 * エンジン側の処理に影響しないことを構造で示す。
 *
 * 入力は standard-900 実生成データ（6 回）のイベント分類
 * （ピーク判定は verify_capacity.c と同じ小セクタ窓）。
 * 異常の付け方：(a) 通常相当（RES_LATE を 7 件だけ散らす、
 * 3 回時代のゴールデンの遅延件数に倣う）、(b) バースト
 * （ピーク外の全件を異常にする最悪ケース）。
 */
#include "seqgen.h"
#include <stdio.h>
#include <string.h>

#define LOG_CAP   8192u
#define AB_RESERVE 256u

/* ---- 提案する集計構造（実機では静的領域に置く） ---- */
typedef struct {
    uint32_t total_executed;
    uint32_t per_result[10];        /* RES_* は 0..9 */
    uint32_t abnormal_total;
    uint32_t abnormal_per_result[10];
    int64_t  max_delay;
    uint32_t max_delay_ev_id;
    uint64_t max_delay_time;
    uint64_t first_abnormal_time;
    uint64_t last_abnormal_time;
    uint32_t abnormal_detail_recorded;
    uint32_t abnormal_detail_in_peak;  /* ピーク詳細として記録された異常 */
    uint32_t abnormal_detail_dropped;
    uint32_t peak_detail_recorded;
    int      overflow_flag;
} log_agg_t;

/* ---- 記録器（参照実装） ---- */
typedef struct {
    exec_log_t det[LOG_CAP];
    uint32_t   det_n;
    uint32_t   abnormal_cap;        /* 異常詳細の上限（容量から算出） */
    log_agg_t  agg;
    uint32_t   guard_lo, guard_hi;  /* 模擬専用：範囲外書き込みの検出 */
} recorder_t;

static void rec_init(recorder_t * r, uint32_t peak_events)
{
    memset(r, 0, sizeof(*r));
    /* 上限は容量計算から：全体 − ピーク詳細 − 予備 */
    r->abnormal_cap = LOG_CAP - peak_events - AB_RESERVE;
    r->guard_lo = 0xDEADBEEFu; r->guard_hi = 0xDEADBEEFu;
}

/* 受動的な記録：実行を止めない。異常＝ result != RES_OK とする */
static void rec_event(recorder_t * r, const exec_log_t * e, int in_peak)
{
    log_agg_t * a = &r->agg;
    a->total_executed++;
    if (e->result < 10) a->per_result[e->result]++;
    int abnormal = (e->result != RES_OK);
    if (abnormal) {
        a->abnormal_total++;
        if (e->result < 10) a->abnormal_per_result[e->result]++;
        if (a->abnormal_total == 1) a->first_abnormal_time = e->executed;
        a->last_abnormal_time = e->executed;
        if (e->delay > a->max_delay) {
            a->max_delay = e->delay;
            a->max_delay_ev_id = e->ev_id;
            a->max_delay_time = e->executed;
        }
    }
    if (in_peak) {
        if (r->det_n < LOG_CAP) {
            r->det[r->det_n++] = *e; a->peak_detail_recorded++;
            if (abnormal) a->abnormal_detail_in_peak++;
        }
        else a->overflow_flag = 1;
    } else if (abnormal) {
        if (a->abnormal_detail_recorded < r->abnormal_cap && r->det_n < LOG_CAP) {
            r->det[r->det_n++] = *e; a->abnormal_detail_recorded++;
        } else {
            a->abnormal_detail_dropped++; a->overflow_flag = 1;
        }
    }
    /* ピーク外正常は集計のみ（詳細を書かない） */
}

/* ---- 入力の分類（verify_capacity.c と同一規則） ---- */
static ev_t events[20000];
static uint16_t words[100000];
static seqgen_out_t out;

static int az_in_peak(double az)
{
    static const double c[2] = { 30.9375, 210.9375 };
    for (int i = 0; i < 2; i++) {
        if (az >= c[i] - 13.5 && az < c[i] - 10.0) return 1;
        if (az >= c[i] + 10.0 && az < c[i] + 13.5) return 1;
    }
    return 0;
}

static int failures = 0;
#define CHECK(cond, msg) do { \
    printf("%s: %s\n", (cond) ? "PASS" : "FAIL", msg); \
    if (!(cond)) failures++; } while (0)

static void run_case(const char * name, int burst)
{
    seqgen_cfg_t cfg;
    seqgen_default_cfg(&cfg);
    cfg.replies_per = 6;
    out.events = events; out.events_cap = 20000;
    out.words = words;   out.words_cap = 100000;
    if (seqgen_generate(&cfg, &out) != 0) { printf("gen failed\n"); failures++; return; }

    /* ピーク件数を先に数える（上限の算出に使う） */
    uint32_t peak_ev = 0; int cur_peak = 0;
    for (uint32_t i = 0; i < out.n_events; i++) {
        const ev_t * e = &events[i];
        if (e->time_kind == TK_ABS) {
            double az = (double)e->time * 360.0 / (double)cfg.scan_us;
            int p = az_in_peak(az);
            if (e->action == EV_PRESENT) cur_peak = p;
            if (p) peak_ev++;
        } else if (cur_peak) peak_ev++;
    }

    static recorder_t rec;
    rec_init(&rec, peak_ev);

    cur_peak = 0;
    uint32_t fed = 0;
    for (uint32_t i = 0; i < out.n_events; i++) {
        const ev_t * e = &events[i];
        int in_peak;
        uint64_t t = e->time;
        if (e->time_kind == TK_ABS) {
            double az = (double)e->time * 360.0 / (double)cfg.scan_us;
            in_peak = az_in_peak(az);
            if (e->action == EV_PRESENT) cur_peak = in_peak;
        } else { in_peak = cur_peak; t = 0; }
        exec_log_t le; memset(&le, 0, sizeof(le));
        le.ev_id = e->ev_id; le.action = (uint8_t)e->action;
        le.scheduled = t; le.executed = t; le.delay = 0; le.result = RES_OK;
        if (burst && !in_peak) {
            le.result = (fed % 7 == 0) ? RES_CONTENTION : RES_LATE;
            le.delay = 100 + (int64_t)(fed % 500);
            le.executed = t + (uint64_t)le.delay;
        } else if (!burst && fed % 1755 == 0 && fed > 0) {
            le.result = RES_LATE; le.delay = 264; le.executed = t + 264;
        }
        rec_event(&rec, &le, in_peak);
        fed++;
    }

    printf("\n--- ケース %s ---\n", name);
    printf("供給 %u 件 / ピーク詳細 %u / 異常総数 %u（詳細 %u、欠落 %u）/ "
           "詳細合計 %u / 最大遅延 %lld\n",
           rec.agg.total_executed, rec.agg.peak_detail_recorded,
           rec.agg.abnormal_total, rec.agg.abnormal_detail_recorded,
           rec.agg.abnormal_detail_dropped, rec.det_n,
           (long long)rec.agg.max_delay);
    uint32_t sum = 0; for (int k = 0; k < 10; k++) sum += rec.agg.per_result[k];
    CHECK(sum == rec.agg.total_executed, "結果別件数の合計＝実行総数");
    CHECK(rec.agg.abnormal_detail_recorded + rec.agg.abnormal_detail_in_peak
          + rec.agg.abnormal_detail_dropped == rec.agg.abnormal_total,
          "異常の詳細記録（ピーク内＋ピーク外）＋欠落＝異常総数");
    CHECK(rec.det_n <= LOG_CAP, "詳細記録が容量を超えない");
    CHECK(rec.guard_lo == 0xDEADBEEFu && rec.guard_hi == 0xDEADBEEFu,
          "バッファ範囲外への書き込みなし（カナリア）");
    if (burst) {
        CHECK(rec.agg.abnormal_detail_dropped > 0, "バーストで欠落が発生し、件数が残る");
        CHECK(rec.agg.first_abnormal_time <= rec.agg.last_abnormal_time &&
              rec.agg.max_delay > 0, "最初・最後の異常時刻と最大遅延が保持される");
        CHECK(rec.agg.overflow_flag == 1, "超過がフラグで明示される（隠れない）");
    } else {
        CHECK(rec.agg.abnormal_detail_dropped == 0, "通常相当では欠落なし");
        CHECK(rec.det_n == rec.agg.peak_detail_recorded +
              rec.agg.abnormal_detail_recorded, "詳細内訳の整合");
    }
}

int main(void)
{
    run_case("通常相当（異常 7 件散在）", 0);
    run_case("異常バースト（ピーク外全件異常）", 1);
    printf("\n%s\n", failures == 0 ? "ALL PASS" : "FAILURES PRESENT");
    return failures ? 1 : 0;
}
