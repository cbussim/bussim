/*
 * test_sim_core.c -- 模擬本体（実行エンジン＋ホスト模擬バックエンド）の
 * 単体試験スイート。ボード非依存。仮想時刻（論理カウント、
 * 1カウント=1µs相当）と模擬相手（読み取り率 0.14語/µs
 * = 7語/50µs の実バス基本条件）で駆動する。
 *
 * 各ケースは入力・期待値・実際値・合否を標準出力へ記録する。
 * 終了コードは失敗ケース数（0 = 全ケース合格）。
 *
 * ビルド: gcc -std=c99 -Wall -Wextra -Werror -I. \
 *   engine.c backend_host.c test_sim_core.c -o test_sim_core
 */
#include "engine.h"
#include "backend_host.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/* engine.c 内部の状態値（engine_seq_state の返値） */
enum { ST_READY = 0, ST_WAIT_TIME, ST_WAIT_SERVED, ST_WAIT_SYNC,
       ST_WAIT_DATA, ST_WAIT_PRESENT, ST_DONE, ST_FAULT };

static int g_case_fail;
static int g_check_fail;
static int g_cases_passed, g_cases_failed;

#define CHECK(cond, ...) do { \
    if (!(cond)) { g_case_fail++; g_check_fail++; \
        printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

#define CASE_BEGIN(num, name) do { \
    g_case_fail = 0; \
    printf("== Case %d: %s\n", num, name); \
} while (0)

#define CASE_END(num) do { \
    if (g_case_fail == 0) { g_cases_passed++; printf("Case %d: PASS\n\n", num); } \
    else { g_cases_failed++; printf("Case %d: FAIL (%d checks)\n\n", num, g_case_fail); } \
} while (0)

static ev_t mk(uint32_t id, uint8_t tk, uint64_t t, uint8_t action)
{
    ev_t e; memset(&e, 0, sizeof(e));
    e.ev_id = id; e.time_kind = tk; e.time = t; e.action = action;
    e.prov = PROV_GENERATED;
    return e;
}
static ev_t mk_present(uint32_t id, uint64_t t, uint16_t region,
                       uint32_t off, uint32_t len, uint32_t gen)
{
    ev_t e = mk(id, TK_ABS, t, EV_PRESENT);
    e.region = region; e.offset = off; e.length = len; e.generation = gen;
    return e;
}

static void run_until(host_backend_t *hb, engine_t *e, uint64_t t_end, uint64_t step)
{
    /* 現在時刻でまず1回ステップする（t=0 のイベントを
     * 最初の時刻進みで遅らせないため） */
    engine_step(e);
    int guard = 0;
    while (host_backend_now(hb) < t_end && !engine_all_done(e) && guard++ < 2000000)
    {
        uint64_t remain = t_end - host_backend_now(hb);
        host_backend_advance(hb, remain < step ? remain : step);
        engine_step(e);
    }
}

static const exec_log_t *log_find(engine_t *e, uint32_t ev_id)
{
    for (uint32_t i = 0; i < engine_log_count(e); i++)
    {
        const exec_log_t *r = engine_log(e, i);
        if (r->ev_id == ev_id) return r;
    }
    return NULL;
}
static int log_count_result(engine_t *e, uint8_t result)
{
    int n = 0;
    for (uint32_t i = 0; i < engine_log_count(e); i++)
        if (engine_log(e, i)->result == result) n++;
    return n;
}

/* ログの要約（再実行の同一性比較用） */
typedef struct { uint32_t n; uint64_t served; int64_t max_delay;
                 uint32_t ids[64]; uint8_t results[64]; uint64_t execs[64]; } sig_t;
static void capture_sig(engine_t *e, host_backend_t *hb, sig_t *s)
{
    memset(s, 0, sizeof(*s));
    s->n = engine_log_count(e);
    s->served = hb->served;
    engine_stats_t st; engine_stats(e, &st);
    s->max_delay = st.max_delay;
    uint32_t m = s->n < 64 ? s->n : 64;
    for (uint32_t i = 0; i < m; i++)
    {
        const exec_log_t *r = engine_log(e, i);
        s->ids[i] = r->ev_id; s->results[i] = r->result; s->execs[i] = r->executed;
    }
}
static bool sig_equal(const sig_t *a, const sig_t *b)
{
    if (a->n != b->n || a->served != b->served || a->max_delay != b->max_delay)
        return false;
    uint32_t m = a->n < 64 ? a->n : 64;
    for (uint32_t i = 0; i < m; i++)
        if (a->ids[i] != b->ids[i] || a->results[i] != b->results[i] ||
            a->execs[i] != b->execs[i]) return false;
    return true;
}

static const region_desc_t REG_FULL[] = {
    { .id = 0, .capacity_words = 10000, .loaded_words = 10000, .generation = 1, .owner_seq = -1 },
};
#define RATE_STD 0.14 /* 7語 / 50µs */

/* ---- Case 1: 単一イベント ---- */
static void case1(void)
{
    CASE_BEGIN(1, "単一イベント（提示→完了）");
    printf("  input: PRESENT 7 words @1000 (region 0, off 0), END. rate 0.14\n");
    printf("  expect: presented at 1000, served 7, seq DONE, log has the present\n");
    static ev_t s[2];
    s[0] = mk_present(1, 1000, 0, 0, 7, 1);
    s[1] = mk(2, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = { { .seq_id = 1, .events = s, .n_events = 2 } };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    CHECK(e != NULL, "create");
    CHECK(engine_validate(e) == 0, "validate == 0");
    engine_start(e, 0);
    run_until(&hb, e, 5000, 10);
    CHECK(engine_all_done(e), "all done");
    CHECK(hb.n_presents == 1 && hb.presents[0].at == 1000,
          "presented once at 1000 (got n=%d at=%llu)", hb.n_presents,
          hb.n_presents ? (unsigned long long) hb.presents[0].at : 0ull);
    CHECK(hb.served == 7, "served == 7 (got %llu)", (unsigned long long) hb.served);
    const exec_log_t *r = log_find(e, 1);
    CHECK(r != NULL && r->result == RES_OK && r->delay == 0,
          "present logged OK with delay 0");
    engine_region_status_t rs;
    CHECK(engine_region_status(e, 0, &rs) && rs.capacity_words == 10000 &&
          rs.loaded_words == 10000 && rs.generation == 1 && !rs.locked,
          "region status: cap 10000, loaded 10000, gen 1, unlocked");
    engine_stats_t st; engine_stats(e, &st);
    printf("  actual: presents=%d served=%llu executed=%llu log=%u done=%u\n",
           hb.n_presents, (unsigned long long) hb.served,
           (unsigned long long) st.executed, st.log_count, st.seqs_done);
    CASE_END(1);
}

/* ---- Case 2: 複数イベント（順序と時刻） ---- */
static void case2(void)
{
    CASE_BEGIN(2, "複数イベント（指定時刻・指定順序）");
    printf("  input: PRESENT @1000/@2000/@3000 (off 0/7/14, 7 words each), END\n");
    printf("  expect: execution in input order at the specified times, served 21\n");
    static ev_t s[4];
    s[0] = mk_present(1, 1000, 0, 0, 7, 1);
    s[1] = mk_present(2, 2000, 0, 7, 7, 1);
    s[2] = mk_present(3, 3000, 0, 14, 7, 1);
    s[3] = mk(4, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = { { .seq_id = 1, .events = s, .n_events = 4 } };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 8000, 10);
    CHECK(engine_all_done(e), "all done");
    CHECK(hb.n_presents == 3, "3 presents (got %d)", hb.n_presents);
    if (hb.n_presents == 3)
    {
        CHECK(hb.presents[0].at == 1000 && hb.presents[1].at == 2000 &&
              hb.presents[2].at == 3000, "presented at 1000/2000/3000");
        CHECK(hb.presents[0].offset == 0 && hb.presents[1].offset == 7 &&
              hb.presents[2].offset == 14, "offsets in input order");
    }
    CHECK(hb.served == 21, "served == 21 (got %llu)", (unsigned long long) hb.served);
    printf("  actual: presents=%d served=%llu\n", hb.n_presents,
           (unsigned long long) hb.served);
    CASE_END(2);
}

/* ---- Case 3: 同時刻イベント（調停） ---- */
static void case3(void)
{
    CASE_BEGIN(3, "同時刻イベント（調停優先度）");
    printf("  input: seq A (prio 1) PRESENT @1000 off 0; seq B (prio 2) PRESENT @1000 off 100; 7 words each\n");
    printf("  expect: higher-prio B presents first at 1000; A follows at 1050 as RES_CONTENTION\n");
    static ev_t sa[2], sb[2];
    sa[0] = mk_present(1, 1000, 0, 0, 7, 1);
    sa[1] = mk(2, TK_NONE, 0, EV_END);
    sb[0] = mk_present(3, 1000, 0, 100, 7, 1);
    sb[1] = mk(4, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sa, .n_events = 2 },
        { .seq_id = 2, .arb_prio = 2, .events = sb, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 6000, 10);
    CHECK(engine_all_done(e), "all done");
    CHECK(hb.n_presents == 2, "2 presents (got %d)", hb.n_presents);
    if (hb.n_presents == 2)
    {
        CHECK(hb.presents[0].offset == 100 && hb.presents[0].at == 1000,
              "B (prio 2) first at 1000");
        CHECK(hb.presents[1].offset == 0 && hb.presents[1].at == 1050,
              "A second at 1050 (got at=%llu)",
              (unsigned long long) hb.presents[1].at);
    }
    const exec_log_t *ra = log_find(e, 1);
    CHECK(ra != NULL && ra->result == RES_CONTENTION && ra->delay == 50,
          "A logged as contention with delay 50");
    printf("  actual: order off=%u@%llu then off=%u@%llu\n",
           hb.n_presents > 0 ? hb.presents[0].offset : 0,
           hb.n_presents > 0 ? (unsigned long long) hb.presents[0].at : 0ull,
           hb.n_presents > 1 ? hb.presents[1].offset : 0,
           hb.n_presents > 1 ? (unsigned long long) hb.presents[1].at : 0ull);
    CASE_END(3);
}

/* ---- Case 4: イベント集中（連続提示の直列化と遅延記録） ---- */
static void case4(void)
{
    CASE_BEGIN(4, "イベント集中（間隔10µs、1提示50µs）");
    printf("  input: PRESENT @0/@10/@20, 7 words each, rate 0.14 (50 counts per present)\n");
    printf("  expect: presents serialised at 0/50/100, delays 0/40/80, contention x2, max delay 80\n");
    static ev_t s[4];
    s[0] = mk_present(1, 0, 0, 0, 7, 1);
    s[1] = mk_present(2, 10, 0, 7, 7, 1);
    s[2] = mk_present(3, 20, 0, 14, 7, 1);
    s[3] = mk(4, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = { { .seq_id = 1, .events = s, .n_events = 4 } };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    run_until(&hb, e, 5000, 5);
    CHECK(engine_all_done(e), "all done");
    if (hb.n_presents == 3)
    {
        CHECK(hb.presents[0].at == 0 && hb.presents[1].at == 50 &&
              hb.presents[2].at == 100, "presents at 0/50/100 (got %llu/%llu/%llu)",
              (unsigned long long) hb.presents[0].at,
              (unsigned long long) hb.presents[1].at,
              (unsigned long long) hb.presents[2].at);
    } else CHECK(0, "3 presents (got %d)", hb.n_presents);
    engine_stats_t st; engine_stats(e, &st);
    CHECK(st.n_contention == 2, "contention == 2 (got %u)", st.n_contention);
    CHECK(st.max_delay == 80, "max delay == 80 (got %lld)", (long long) st.max_delay);
    printf("  actual: contention=%u max_delay=%lld served=%llu\n",
           st.n_contention, (long long) st.max_delay,
           (unsigned long long) hb.served);
    CASE_END(4);
}

/* ---- Case 5: ハンドシェイク正常応答 ---- */
static void case5(void)
{
    CASE_BEGIN(5, "ハンドシェイク正常応答（提示→読了待ち→信号出力）");
    printf("  input: PRESENT 7 words @1000, WAIT_SERVED +7, IRQ_SET line2=1, MARK, END\n");
    printf("  expect: IRQ line 2 rises at 1050 (7 words at 0.14), transition recorded, served 7\n");
    static ev_t s[5];
    s[0] = mk_present(1, 1000, 0, 0, 7, 1);
    s[1] = mk(2, TK_NONE, 0, EV_WAIT_SERVED); s[1].cond_val = 7;
    s[2] = mk(3, TK_NONE, 0, EV_IRQ_SET); s[2].aux = 2 | (1 << 8);
    s[3] = mk(4, TK_NONE, 0, EV_MARK);
    s[4] = mk(5, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = { { .seq_id = 1, .events = s, .n_events = 5 } };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 6000, 10);
    CHECK(engine_all_done(e), "all done");
    CHECK(hb.served == 7, "served == 7");
    CHECK(hb.irq[2] == 1, "irq line 2 == 1");
    CHECK(hb.n_irq_log == 1 && hb.irq_log[0].line == 2 &&
          hb.irq_log[0].value == 1 && hb.irq_log[0].at == 1050,
          "irq transition recorded at 1050 (got n=%d at=%llu)", hb.n_irq_log,
          hb.n_irq_log ? (unsigned long long) hb.irq_log[0].at : 0ull);
    printf("  actual: irq transitions=%d first at=%llu served=%llu\n",
           hb.n_irq_log,
           hb.n_irq_log ? (unsigned long long) hb.irq_log[0].at : 0ull,
           (unsigned long long) hb.served);
    CASE_END(5);
}

/* ---- Case 6: 応答遅延の注入 ---- */
static void case6(void)
{
    CASE_BEGIN(6, "応答遅延（相手が300µs応答しない）");
    printf("  input: PRESENT @1000, WAIT_SERVED +7, MARK, END; peer disabled until t=1300\n");
    printf("  expect: MARK not executed while peer is off; executed at 1350 after peer resumes\n");
    static ev_t s[4];
    s[0] = mk_present(1, 1000, 0, 0, 7, 1);
    s[1] = mk(2, TK_NONE, 0, EV_WAIT_SERVED); s[1].cond_val = 7;
    s[2] = mk(3, TK_NONE, 0, EV_MARK);
    s[3] = mk(4, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = { { .seq_id = 1, .events = s, .n_events = 4 } };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    hb.peer_enabled = false; /* 応答遅延の注入 */
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 1300, 10);
    CHECK(log_find(e, 3) == NULL, "MARK not executed while peer off");
    CHECK(!engine_all_done(e), "not done while peer off");
    hb.peer_enabled = true; /* 応答再開 */
    run_until(&hb, e, 6000, 10);
    CHECK(engine_all_done(e), "done after peer resumed");
    const exec_log_t *m = log_find(e, 3);
    CHECK(m != NULL && m->executed == 1350,
          "MARK executed at 1350 (got %llu)",
          m ? (unsigned long long) m->executed : 0ull);
    printf("  actual: MARK executed=%llu served=%llu\n",
           m ? (unsigned long long) m->executed : 0ull,
           (unsigned long long) hb.served);
    CASE_END(6);
}

/* ---- Case 7: タイムアウト（バリア／応答待ちの異常終了） ---- */
static void case7(void)
{
    CASE_BEGIN(7, "タイムアウトと異常終了");
    printf("  input(a): WAIT_SYNC barrier (timeout 1000), partner arrives at 5000\n");
    printf("  expect(a): RES_SYNC_TIMEOUT recorded, waiter FAULT, stats timeouts >= 1\n");
    static ev_t sa[3], sb[3];
    sa[0] = mk(71, TK_NONE, 0, EV_WAIT_SYNC); sa[0].aux = 1;
    sa[1] = mk(72, TK_NONE, 0, EV_MARK);
    sa[2] = mk(73, TK_NONE, 0, EV_END);
    sb[0] = mk(74, TK_NONE, 0, EV_WAIT_TIME); sb[0].time = 5000;
    sb[1] = mk(75, TK_NONE, 0, EV_WAIT_SYNC); sb[1].aux = 1;
    sb[2] = mk(76, TK_NONE, 0, EV_END);
    static const barrier_desc_t bars[] = {
        { .id = 1, .participants = {1, 2}, .n_participants = 2, .timeout = 1000 },
    };
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .events = sa, .n_events = 3 },
        { .seq_id = 2, .events = sb, .n_events = 3 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, bars, 1, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 9000, 50);
    CHECK(engine_seq_state(e, 1) == ST_FAULT, "waiter faulted by timeout");
    CHECK(log_count_result(e, RES_SYNC_TIMEOUT) >= 1, "timeout recorded");
    engine_stats_t st; engine_stats(e, &st);
    CHECK(st.n_timeouts >= 1, "stats timeouts >= 1 (got %u)", st.n_timeouts);
    printf("  actual(a): timeouts=%u errors=%u\n", st.n_timeouts, st.n_errors);

    printf("  input(b): PRESENT + WAIT_SERVED with peer permanently off; supervisor stops at t=2000\n");
    printf("  expect(b): stop releases the wait as RES_SYNC_ERROR, present cleared, seq FAULT\n");
    static ev_t s2[3];
    s2[0] = mk_present(1, 1000, 0, 0, 7, 1);
    s2[1] = mk(2, TK_NONE, 0, EV_WAIT_SERVED); s2[1].cond_val = 7;
    s2[2] = mk(3, TK_NONE, 0, EV_END);
    const seq_desc_t seqs2[] = { { .seq_id = 1, .events = s2, .n_events = 3 } };
    host_backend_t hb2; host_backend_init(&hb2, 32, RATE_STD);
    hb2.peer_enabled = false; /* 無応答の注入 */
    backend_t be2 = host_backend_iface(&hb2);
    engine_t *e2 = engine_create(&be2, seqs2, 1, NULL, 0, REG_FULL, 1);
    engine_start(e2, 0);
    run_until(&hb2, e2, 2000, 10);
    CHECK(!engine_all_done(e2), "blocked before stop");
    engine_stop(e2); /* 監督側の期限による停止（sim_app の方式） */
    CHECK(engine_seq_state(e2, 1) == ST_FAULT, "seq FAULT after stop");
    CHECK(hb2.present_active == false, "present cleared by stop");
    const exec_log_t *w = log_find(e2, 2);
    CHECK(w != NULL && w->result == RES_SYNC_ERROR,
          "wait released as RES_SYNC_ERROR");
    printf("  actual(b): state=%d wait result=%d present_active=%d\n",
           engine_seq_state(e2, 1), w ? w->result : -1, (int) hb2.present_active);
    CASE_END(7);
}

/* ---- Case 8: STOP・RESET・再実行（同一エンジン） ---- */
static void case8(void)
{
    CASE_BEGIN(8, "STOP・RESET・再実行");
    printf("  input: barrier-timeout scenario run twice on the SAME engine (stop + start)\n");
    printf("  expect: second run's log is identical to the first (run state fully reset)\n");
    static ev_t sa[3], sb[3];
    sa[0] = mk(71, TK_NONE, 0, EV_WAIT_SYNC); sa[0].aux = 1;
    sa[1] = mk(72, TK_NONE, 0, EV_MARK);
    sa[2] = mk(73, TK_NONE, 0, EV_END);
    sb[0] = mk(74, TK_NONE, 0, EV_WAIT_TIME); sb[0].time = 5000;
    sb[1] = mk(75, TK_NONE, 0, EV_WAIT_SYNC); sb[1].aux = 1;
    sb[2] = mk(76, TK_NONE, 0, EV_END);
    static const barrier_desc_t bars[] = {
        { .id = 1, .participants = {1, 2}, .n_participants = 2, .timeout = 1000 },
    };
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .events = sa, .n_events = 3 },
        { .seq_id = 2, .events = sb, .n_events = 3 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, bars, 1, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 9000, 50);
    sig_t sig1, sig2;
    capture_sig(e, &hb, &sig1);
    engine_stop(e);
    host_backend_init(&hb, 32, 0.0); /* 仮想時刻と相手も初期状態へ */
    engine_start(e, 0);              /* RESET + 再実行 */
    run_until(&hb, e, 9000, 50);
    capture_sig(e, &hb, &sig2);
    CHECK(sig_equal(&sig1, &sig2), "re-run log identical (n=%u vs %u)",
          sig1.n, sig2.n);
    CHECK(log_count_result(e, RES_SYNC_TIMEOUT) >= 1,
          "barrier timeout recurs identically after reset");

    printf("  input(b): handshake scenario stopped mid-present at t=1020, then re-run\n");
    printf("  expect(b): re-run completes cleanly (served 7, MARK executed)\n");
    static ev_t s2[4];
    s2[0] = mk_present(1, 1000, 0, 0, 7, 1);
    s2[1] = mk(2, TK_NONE, 0, EV_WAIT_SERVED); s2[1].cond_val = 7;
    s2[2] = mk(3, TK_NONE, 0, EV_MARK);
    s2[3] = mk(4, TK_NONE, 0, EV_END);
    const seq_desc_t seqs2[] = { { .seq_id = 1, .events = s2, .n_events = 4 } };
    host_backend_t hb2; host_backend_init(&hb2, 32, RATE_STD);
    backend_t be2 = host_backend_iface(&hb2);
    engine_t *e2 = engine_create(&be2, seqs2, 1, NULL, 0, REG_FULL, 1);
    engine_start(e2, 0);
    run_until(&hb2, e2, 1020, 10);
    engine_stop(e2);
    CHECK(hb2.present_active == false, "present cleared at mid-run stop");
    host_backend_init(&hb2, 32, RATE_STD);
    engine_start(e2, 0);
    run_until(&hb2, e2, 6000, 10);
    CHECK(engine_all_done(e2), "re-run done");
    CHECK(hb2.served == 7 && log_find(e2, 3) != NULL,
          "re-run served 7 and MARK executed");
    printf("  actual: rerun served=%llu log=%u\n",
           (unsigned long long) hb2.served, engine_log_count(e2));
    CASE_END(8);
}

/* ---- Case 9: バッファ境界（容量・逐次ロード・世代・記録溢れ） ---- */
static void case9(void)
{
    CASE_BEGIN(9, "バッファ境界条件");
    printf("  input(a): region capacity 14; PRESENT off7 len7 (== cap) and off8 len7 (> cap)\n");
    printf("  expect(a): first validates, second is a validation error\n");
    static const region_desc_t reg14[] = {
        { .id = 0, .capacity_words = 14, .loaded_words = 14, .generation = 1, .owner_seq = -1 },
    };
    static ev_t sa[2], sb[2];
    sa[0] = mk_present(1, 1000, 0, 7, 7, 1);
    sa[1] = mk(2, TK_NONE, 0, EV_END);
    sb[0] = mk_present(1, 1000, 0, 8, 7, 1);
    sb[1] = mk(2, TK_NONE, 0, EV_END);
    const seq_desc_t qa[] = { { .seq_id = 1, .events = sa, .n_events = 2 } };
    const seq_desc_t qb[] = { { .seq_id = 1, .events = sb, .n_events = 2 } };
    host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
    backend_t be = host_backend_iface(&hb);
    engine_t *ea = engine_create(&be, qa, 1, NULL, 0, reg14, 1);
    CHECK(engine_validate(ea) == 0, "at-capacity validates");
    engine_t *eb = engine_create(&be, qb, 1, NULL, 0, reg14, 1);
    CHECK(engine_validate(eb) >= 1, "over-capacity is a validation error");

    printf("  input(b): region loaded 7 of 10000; PRESENT off7 len7 waits for data, then extend_load(14)\n");
    printf("  expect(b): underrun recorded once, present proceeds after extension, status loaded=14\n");
    static const region_desc_t reg_partial[] = {
        { .id = 0, .capacity_words = 10000, .loaded_words = 7, .generation = 1, .owner_seq = -1 },
    };
    static ev_t sc[2];
    sc[0] = mk_present(1, 1000, 0, 7, 7, 1);
    sc[1] = mk(2, TK_NONE, 0, EV_END);
    const seq_desc_t qc[] = { { .seq_id = 1, .events = sc, .n_events = 2 } };
    host_backend_t hb2; host_backend_init(&hb2, 32, RATE_STD);
    backend_t be2 = host_backend_iface(&hb2);
    engine_t *ec = engine_create(&be2, qc, 1, NULL, 0, reg_partial, 1);
    engine_start(ec, 0);
    run_until(&hb2, ec, 2000, 10);
    CHECK(hb2.n_presents == 0, "no present before data arrives");
    engine_region_extend_load(ec, 0, 14);
    run_until(&hb2, ec, 6000, 10);
    CHECK(engine_all_done(ec), "done after extension");
    engine_stats_t st; engine_stats(ec, &st);
    CHECK(st.n_underrun == 1, "underrun recorded once (got %u)", st.n_underrun);
    engine_region_status_t rs;
    CHECK(engine_region_status(ec, 0, &rs) && rs.loaded_words == 14,
          "region status loaded == 14");

    printf("  input(c): PRESENT with generation 2 against region generation 1\n");
    printf("  expect(c): engine_start_check fails (stale generation)\n");
    static ev_t sd[2];
    sd[0] = mk_present(1, 1000, 0, 0, 7, 2);
    sd[1] = mk(2, TK_NONE, 0, EV_END);
    const seq_desc_t qd[] = { { .seq_id = 1, .events = sd, .n_events = 2 } };
    engine_t *ed = engine_create(&be, qd, 1, NULL, 0, REG_FULL, 1);
    CHECK(engine_validate(ed) == 0, "validate passes (generation checked at start)");
    CHECK(engine_start_check(ed) == false, "start_check rejects stale generation");

    printf("  input(d): MARK + WAIT_TIME(1) looped x9000 against log capacity %d\n", ENGINE_LOG_MAX);
    printf("  expect(d): log capped at capacity, overflow flag set in stats\n");
    static ev_t sl[4];
    sl[0] = mk(1, TK_NONE, 0, EV_MARK);
    sl[1] = mk(2, TK_NONE, 1, EV_WAIT_TIME); /* 時刻を進めて予算の無進行検出を回避 */
    sl[2] = mk(3, TK_NONE, 0, EV_LOOP); sl[2].target = 0; sl[2].aux = 9000;
    sl[3] = mk(4, TK_NONE, 0, EV_END);
    const seq_desc_t ql[] = { { .seq_id = 1, .events = sl, .n_events = 4 } };
    host_backend_t hb3; host_backend_init(&hb3, 32, 0.0);
    backend_t be3 = host_backend_iface(&hb3);
    engine_t *el = engine_create(&be3, ql, 1, NULL, 0, REG_FULL, 1);
    engine_start(el, 0);
    run_until(&hb3, el, 100000, 10);
    engine_stats_t stl; engine_stats(el, &stl);
    CHECK(engine_all_done(el), "loop run done");
    CHECK(stl.log_count == ENGINE_LOG_MAX && stl.log_overflow,
          "log capped at %d with overflow flag (got %u)", ENGINE_LOG_MAX, stl.log_count);
    printf("  actual(d): log=%u overflow=%d\n", stl.log_count, (int) stl.log_overflow);
    CASE_END(9);
}

/* ---- Case 10: 繰り返し実行（再現性） ---- */
static void case10(void)
{
    CASE_BEGIN(10, "繰り返し実行（同一入力で同一結果）");
    printf("  input: handshake scenario (Case 5) on 3 fresh engines\n");
    printf("  expect: identical log signature, served, and irq time in all runs\n");
    sig_t ref; bool have_ref = false;
    for (int run = 0; run < 3; run++)
    {
        static ev_t s[5];
        s[0] = mk_present(1, 1000, 0, 0, 7, 1);
        s[1] = mk(2, TK_NONE, 0, EV_WAIT_SERVED); s[1].cond_val = 7;
        s[2] = mk(3, TK_NONE, 0, EV_IRQ_SET); s[2].aux = 2 | (1 << 8);
        s[3] = mk(4, TK_NONE, 0, EV_MARK);
        s[4] = mk(5, TK_NONE, 0, EV_END);
        const seq_desc_t seqs[] = { { .seq_id = 1, .events = s, .n_events = 5 } };
        host_backend_t hb; host_backend_init(&hb, 32, RATE_STD);
        backend_t be = host_backend_iface(&hb);
        engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
        engine_start(e, 0);
        run_until(&hb, e, 6000, 10);
        CHECK(engine_all_done(e), "run %d done", run);
        sig_t cur; capture_sig(e, &hb, &cur);
        if (!have_ref) { ref = cur; have_ref = true; }
        else CHECK(sig_equal(&ref, &cur), "run %d identical to run 0", run);
        free(e);
    }
    printf("  actual: 3 runs compared, log=%u served=%llu\n", ref.n,
           (unsigned long long) ref.served);
    CASE_END(10);
}

int main(void)
{
    printf("BusSim sim-core unit tests (host, stub backend, virtual time)\n");
    printf("timing basis: 1 count = 1 us nominal; peer rate 0.14 words/us (7 words / 50 us)\n\n");
    case1(); case2(); case3(); case4(); case5();
    case6(); case7(); case8(); case9(); case10();
    printf("== Summary: %d cases passed, %d cases failed, %d checks failed\n",
           g_cases_passed, g_cases_failed, g_check_fail);
    return g_cases_failed;
}
