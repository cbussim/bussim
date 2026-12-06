/*
 * test_engine.c -- 実行エンジンのホスト検証
 * simulator-architecture.md の §2.4（論理時刻）・§3.2（調停）・
 * §3.4（バッファ整合）・§4.4（同期安全）・§4.5（実行予算）と
 * 基本動作（順序・分岐・繰返し・供給待ち）を検証する。
 * 実機のタイミング成立を主張するものではない（バックエンドは模擬）。
 */
#include <stdio.h>
#include <string.h>
#include "engine.h"
#include "backend_host.h"

enum { ST_READY = 0, ST_WAIT_TIME, ST_WAIT_SERVED, ST_WAIT_SYNC,
       ST_WAIT_DATA, ST_WAIT_PRESENT, ST_DONE, ST_FAULT };

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } \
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
    int guard = 0;
    while (host_backend_now(hb) < t_end && !engine_all_done(e) && guard++ < 1000000)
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

/* 標準の領域（容量10000語、ロード済み10000、世代1） */
static const region_desc_t REG_FULL[] = {
    { .id = 0, .capacity_words = 10000, .loaded_words = 10000, .generation = 1, .owner_seq = -1 },
};

/* ---- 1. 時刻順序（複数シーケンスの前後関係） ---- */
static void test_ordering(void)
{
    ev_t s1[] = { mk(11, TK_ABS, 100, EV_MARK), mk(12, TK_ABS, 150, EV_MARK), mk(13, TK_ABS, 0, EV_END) };
    s1[2].time = 200;
    ev_t s2[] = { mk(21, TK_ABS, 50, EV_MARK), mk(22, TK_ABS, 0, EV_END) };
    s2[1].time = 300;
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 3 },
        { .seq_id = 2, .arb_prio = 1, .events = s2, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, NULL, 0, REG_FULL, 1);
    CHECK(e != NULL, "create");
    CHECK(engine_validate(e) == 0, "validate");
    engine_start(e, 0);
    run_until(&hb, e, 1000, 10);
    CHECK(engine_all_done(e), "all done");
    CHECK(engine_log_count(e) >= 3, "log count");
    if (engine_log_count(e) >= 3)
    {
        CHECK(engine_log(e, 0)->ev_id == 21, "order 21 first");
        CHECK(engine_log(e, 1)->ev_id == 11, "order 11 second");
        CHECK(engine_log(e, 2)->ev_id == 12, "order 12 third");
        CHECK(engine_log(e, 0)->executed == 50, "executed time 50");
    }
}

/* ---- 2. WAIT_SERVED と IRQ_SET ---- */
static void test_served_and_irq(void)
{
    static ev_t s1[5];
    s1[0] = mk_present(31, 0, 0, 0, 10, 1);
    s1[1] = mk(32, TK_NONE, 0, EV_WAIT_SERVED); s1[1].cond_val = 10;
    s1[2] = mk(33, TK_NONE, 0, EV_IRQ_SET);    s1[2].aux = 2 | (1u << 8);
    s1[3] = mk(34, TK_NONE, 0, EV_MARK);
    s1[4] = mk(35, TK_NONE, 0, EV_END);
    static const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 5 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.1); /* 10カウント/語 */
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 90, 10);
    CHECK(log_find(e, 34) == NULL, "mark not yet at t=90");
    run_until(&hb, e, 1000, 10);
    const exec_log_t *m = log_find(e, 34);
    CHECK(m != NULL, "mark executed");
    if (m) CHECK(m->executed >= 100 && m->executed <= 300, "mark after served");
    CHECK(hb.irq[2] == 1, "irq line 2 set");
    CHECK(hb.served == 10, "served 10 words");
}

/* ---- 3. BRANCH と LOOP ---- */
static void test_branch_loop(void)
{
    static ev_t s1[7];
    s1[0] = mk_present(41, 0, 0, 0, 5, 1);
    s1[1] = mk(42, TK_NONE, 0, EV_WAIT_SERVED); s1[1].cond_val = 5;
    s1[2] = mk(43, TK_NONE, 0, EV_LOOP); s1[2].target = 0; s1[2].aux = 2; /* 追加2回 */
    s1[3] = mk(44, TK_NONE, 0, EV_BRANCH); s1[3].cond = COND_ALWAYS; s1[3].target = 5;
    s1[4] = mk(45, TK_NONE, 0, EV_MARK);  /* 到達しないはず */
    s1[5] = mk(46, TK_NONE, 0, EV_MARK);
    s1[6] = mk(47, TK_NONE, 0, EV_END);
    static const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 7 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 100.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    CHECK(engine_validate(e) == 0, "validate");
    engine_start(e, 0);
    run_until(&hb, e, 10000, 10);
    CHECK(engine_all_done(e), "done");
    CHECK(hb.n_presents == 3, "loop made 3 presents");
    CHECK(hb.served == 15, "served 15 total");
    CHECK(log_find(e, 45) == NULL, "skipped mark absent");
    CHECK(log_find(e, 46) != NULL, "branch target mark present");
}

/* ---- 4. 調停優先度はタスク優先度と独立（§3.2） ---- */
static void arb_case(uint8_t pa, uint8_t pb, uint32_t expect_first_off)
{
    static ev_t sc[2], sa[3], sb[2];
    sc[0] = mk_present(51, 0, 0, 0, 100, 1);
    sc[1] = mk(52, TK_NONE, 0, EV_END);
    sa[0] = mk_present(53, 10, 0, 100, 10, 1);
    sa[1] = mk(54, TK_NONE, 0, EV_MARK);
    sa[2] = mk(55, TK_NONE, 0, EV_END);
    sb[0] = mk_present(56, 10, 0, 200, 10, 1);
    sb[1] = mk(57, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sc, .n_events = 2 },
        { .seq_id = 2, .arb_prio = pa, .events = sa, .n_events = 3 },
        { .seq_id = 3, .arb_prio = pb, .events = sb, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.1); /* 100語=1000カウント */
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 3, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 100000, 10);
    CHECK(hb.n_presents == 3, "3 presents");
    if (hb.n_presents == 3)
        CHECK(hb.presents[1].offset == expect_first_off, "arbitration order");
    CHECK(log_count_result(e, RES_CONTENTION) >= 1, "contention recorded");
}
static void test_arbitration(void)
{
    arb_case(5, 3, 100);  /* A(arb5) が先 */
    arb_case(3, 5, 200);  /* 入れ替えると B(arb5) が先 */
}

/* ---- 5. WAIT_SYNC：成功・タイムアウト・参加者消失・循環待ち（§4.4） ---- */
static void test_sync_ok(void)
{
    static ev_t sa[4], sb[4];
    sa[0] = mk(61, TK_NONE, 0, EV_WAIT_TIME); sa[0].time = 100;
    sa[1] = mk(62, TK_NONE, 0, EV_WAIT_SYNC); sa[1].aux = 1;
    sa[2] = mk(63, TK_NONE, 0, EV_MARK);
    sa[3] = mk(64, TK_NONE, 0, EV_END);
    sb[0] = mk(65, TK_NONE, 0, EV_WAIT_TIME); sb[0].time = 300;
    sb[1] = mk(66, TK_NONE, 0, EV_WAIT_SYNC); sb[1].aux = 1;
    sb[2] = mk(67, TK_NONE, 0, EV_MARK);
    sb[3] = mk(68, TK_NONE, 0, EV_END);
    static const barrier_desc_t bars[] = {
        { .id = 1, .participants = {1, 2}, .n_participants = 2, .timeout = 10000 },
    };
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sa, .n_events = 4 },
        { .seq_id = 2, .arb_prio = 1, .events = sb, .n_events = 4 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, bars, 1, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 5000, 10);
    CHECK(engine_all_done(e), "sync ok done");
    const exec_log_t *m = log_find(e, 63);
    CHECK(m != NULL && m->executed >= 300, "both released at 300");
    CHECK(log_count_result(e, RES_SYNC_TIMEOUT) == 0, "no timeout");
}

static void test_sync_timeout(void)
{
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
        { .seq_id = 1, .arb_prio = 1, .events = sa, .n_events = 3 },
        { .seq_id = 2, .arb_prio = 1, .events = sb, .n_events = 3 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, bars, 1, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 9000, 50);
    CHECK(engine_seq_state(e, 1) == ST_FAULT, "waiter faulted by timeout");
    CHECK(log_count_result(e, RES_SYNC_TIMEOUT) >= 1, "timeout recorded");
    CHECK(log_find(e, 72) == NULL, "mark after failed sync absent");
}

static void test_sync_vanish(void)
{
    static ev_t sa[3], sb[1];
    sa[0] = mk(81, TK_NONE, 0, EV_WAIT_SYNC); sa[0].aux = 1;
    sa[1] = mk(82, TK_NONE, 0, EV_MARK);
    sa[2] = mk(83, TK_NONE, 0, EV_END);
    sb[0] = mk(84, TK_NONE, 0, EV_END);
    static const barrier_desc_t bars[] = {
        { .id = 1, .participants = {1, 2}, .n_participants = 2, .timeout = 100000 },
    };
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sa, .n_events = 3 },
        { .seq_id = 2, .arb_prio = 1, .events = sb, .n_events = 1 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, bars, 1, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 1000, 10);
    CHECK(engine_seq_state(e, 1) == ST_FAULT, "waiter released by vanish");
    CHECK(log_count_result(e, RES_SYNC_ERROR) >= 1, "sync error recorded");
    CHECK(log_find(e, 82) == NULL, "mark absent");
}

static void test_sync_deadlock(void)
{
    static ev_t sa[2], sb[2];
    sa[0] = mk(91, TK_NONE, 0, EV_WAIT_SYNC); sa[0].aux = 1;
    sa[1] = mk(92, TK_NONE, 0, EV_END);
    sb[0] = mk(93, TK_NONE, 0, EV_WAIT_SYNC); sb[0].aux = 2;
    sb[1] = mk(94, TK_NONE, 0, EV_END);
    static const barrier_desc_t bars[] = {
        { .id = 1, .participants = {1, 2}, .n_participants = 2, .timeout = 0, .allow_infinite = true },
        { .id = 2, .participants = {1, 2}, .n_participants = 2, .timeout = 0, .allow_infinite = true },
    };
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sa, .n_events = 2 },
        { .seq_id = 2, .arb_prio = 1, .events = sb, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, bars, 2, REG_FULL, 1);
    engine_start(e, 0);
    for (int i = 0; i < 20 && !engine_all_done(e); i++)
    {
        host_backend_advance(&hb, 10);
        engine_step(e);
    }
    CHECK(engine_all_done(e), "deadlock resolved (both faulted)");
    CHECK(log_count_result(e, RES_SYNC_DEADLOCK) >= 1, "deadlock recorded");
}

/* ---- 6. 実行予算：時間の進まないループ／実行回数（§4.5） ---- */
static void test_budget_progress(void)
{
    static ev_t sx[1], sy[2];
    sx[0] = mk(101, TK_NONE, 0, EV_BRANCH); sx[0].cond = COND_ALWAYS; sx[0].target = 0;
    sy[0] = mk(102, TK_ABS, 50, EV_MARK);
    sy[1] = mk(103, TK_ABS, 60, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sx, .n_events = 1, .progress_window = 100 },
        { .seq_id = 2, .arb_prio = 1, .events = sy, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 2, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 1000, 10);
    CHECK(engine_seq_state(e, 1) == ST_FAULT, "looper faulted");
    CHECK(log_count_result(e, RES_BUDGET) >= 1, "budget recorded");
    CHECK(log_find(e, 102) != NULL, "other sequence unaffected");
}

static void test_budget_count(void)
{
    static ev_t sx[2];
    sx[0] = mk(111, TK_NONE, 0, EV_WAIT_TIME); sx[0].time = 0;
    sx[1] = mk(112, TK_NONE, 0, EV_LOOP); sx[1].target = 0; sx[1].aux = 100000;
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = sx, .n_events = 2, .budget_max_events = 500 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    for (int i = 0; i < 100000 && !engine_all_done(e); i++) engine_step(e);
    CHECK(engine_seq_state(e, 1) == ST_FAULT, "count budget faulted");
    CHECK(log_count_result(e, RES_BUDGET) >= 1, "budget recorded");
}

/* ---- 7. 論理時刻：狭幅カウンタの折り返し（§2.4） ---- */
static void test_time_wrap(void)
{
    static ev_t s1[4];
    s1[0] = mk(121, TK_ABS, 300, EV_MARK);
    s1[1] = mk(122, TK_ABS, 70000, EV_MARK);
    s1[2] = mk(123, TK_ABS, (1ull << 40) + 12345, EV_MARK);
    s1[3] = mk(124, TK_ABS, (1ull << 40) + 20000, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 4 },
    };
    host_backend_t hb; host_backend_init(&hb, 8, 0.0); /* 8ビットカウンタ */
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    const uint64_t targets[] = {300, 70000, (1ull << 40) + 12345, (1ull << 40) + 20000};
    for (int i = 0; i < 4; i++)
    {
        uint64_t now = host_backend_now(&hb);
        if (targets[i] > now) host_backend_advance(&hb, targets[i] - now);
        engine_step(e);
    }
    CHECK(engine_all_done(e), "wrap run done");
    const exec_log_t *m1 = log_find(e, 121), *m2 = log_find(e, 122), *m3 = log_find(e, 123);
    CHECK(m1 && m1->executed == 300, "t=300 exact");
    CHECK(m2 && m2->executed == 70000, "t=70000 exact");
    CHECK(m3 && m3->executed == ((1ull << 40) + 12345), "t=2^40+ exact");
    CHECK(m3 && m3->delay == 0, "no delay across wraps");
}

/* ---- 8. バッファ整合：検証・世代・ロック・欠乏（§3.4） ---- */
static void test_buffer_validation(void)
{
    static ev_t s1[1];
    s1[0] = mk_present(131, 0, 0, 9000, 2000, 1); /* capacity 10000 を超過 */
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 1 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    CHECK(engine_validate(e) >= 1, "range error detected");
}

static void test_buffer_stale(void)
{
    static ev_t s1[2];
    s1[0] = mk_present(141, 100, 0, 0, 10, 1);
    s1[1] = mk(142, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 1.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    CHECK(engine_start_check(e), "start check passes at gen 1");
    engine_start(e, 0);
    run_until(&hb, e, 50, 10);
    CHECK(engine_region_bump_generation(e, 0), "bump generation");
    run_until(&hb, e, 500, 10);
    CHECK(engine_seq_state(e, 1) == ST_FAULT, "stale present faulted");
    CHECK(log_count_result(e, RES_DATA_STALE) == 1, "stale recorded");
    CHECK(hb.n_presents == 0, "stale data never presented");
}

static void test_buffer_lock_and_underrun(void)
{
    /* ロック：提示中は範囲内への書き込み禁止 */
    static ev_t s1[2];
    s1[0] = mk_present(151, 0, 0, 0, 50, 1);
    s1[1] = mk(152, TK_NONE, 0, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0); /* 相手は読まない */
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e, 0);
    run_until(&hb, e, 100, 10);
    CHECK(hb.n_presents == 1, "presented");
    CHECK(!engine_region_write(e, 0, 10, 5), "write into locked range rejected");
    CHECK(engine_region_write(e, 0, 100, 5), "write outside lock ok");
    hb.peer_enabled = true; hb.rate = 10.0;
    run_until(&hb, e, 1000, 10);
    CHECK(engine_region_write(e, 0, 10, 5), "write after completion ok");

    /* 欠乏：ロード不足では提示せず、到着で再開する */
    static const region_desc_t reg_part[] = {
        { .id = 0, .capacity_words = 1000, .loaded_words = 10, .generation = 1, .owner_seq = -1 },
    };
    static ev_t s2[3];
    s2[0] = mk_present(161, 0, 0, 0, 20, 1);
    s2[1] = mk(162, TK_NONE, 0, EV_MARK);
    s2[2] = mk(163, TK_NONE, 0, EV_END);
    const seq_desc_t seqs2[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s2, .n_events = 3 },
    };
    host_backend_t hb2; host_backend_init(&hb2, 32, 10.0);
    backend_t be2 = host_backend_iface(&hb2);
    engine_t *e2 = engine_create(&be2, seqs2, 1, NULL, 0, reg_part, 1);
    engine_start(e2, 0);
    run_until(&hb2, e2, 500, 10);
    CHECK(hb2.n_presents == 0, "no present while underrun");
    CHECK(log_count_result(e2, RES_DATA_UNDERRUN) >= 1, "underrun recorded");
    CHECK(engine_region_extend_load(e2, 0, 20), "extend load");
    run_until(&hb2, e2, 2000, 10);
    CHECK(hb2.n_presents == 1, "present after arrival");
    CHECK(log_find(e2, 162) != NULL, "sequence resumed");
}

/* ---- 9. 静的確保版（実機向けメモリ管理） ---- */
static void test_static_create(void)
{
    static uint8_t storage[1024 * 1024];
    static ev_t s1[2];
    s1[0] = mk(171, TK_ABS, 10, EV_MARK);
    s1[1] = mk(172, TK_ABS, 20, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 2 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 0.0);
    backend_t be = host_backend_iface(&hb);
    CHECK(engine_storage_size() <= sizeof(storage), "storage fits");
    engine_t *e = engine_create_static(storage, sizeof(storage), &be, seqs, 1, NULL, 0, REG_FULL, 1);
    CHECK(e != NULL, "static create");
    CHECK(engine_create_static(storage, 16, &be, seqs, 1, NULL, 0, REG_FULL, 1) == NULL,
          "undersized storage rejected");
    if (e)
    {
        engine_start(e, 0);
        run_until(&hb, e, 100, 10);
        CHECK(log_find(e, 171) != NULL, "static engine runs");
    }
}

/* ---- 10. アーミングと期限超過 ---- */
static void test_arming_late(void)
{
    static ev_t s1[3];
    s1[0] = mk_present(801, 1000, 0, 0, 7, 1);
    s1[1] = mk(802, TK_NONE, 0, EV_WAIT_SERVED); s1[1].cond_val = 7;
    s1[2] = mk(803, TK_ABS, 1200, EV_END);
    const seq_desc_t seqs[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s1, .n_events = 3 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 1.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_set_timing(e, 0, 5000);          /* arm_lead = 5000 */
    engine_start(e, 0);
    engine_step(e);
    CHECK(hb.arm_count == 1 && hb.arm_at == 1000, "armed once, ahead of t=1000");
    engine_step(e);
    CHECK(hb.arm_count == 1, "arm not repeated");
    run_until(&hb, e, 3000, 10);
    const exec_log_t *p = log_find(e, 801);
    CHECK(p && p->result == RES_OK, "armed present executed on time");
    CHECK(engine_all_done(e), "armed run completes");

    /* arm_lead = 0 ではアーミングしない（従来動作） */
    host_backend_t hb2; host_backend_init(&hb2, 32, 1.0);
    backend_t be2 = host_backend_iface(&hb2);
    engine_t *e2 = engine_create(&be2, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_start(e2, 0);
    run_until(&hb2, e2, 3000, 10);
    CHECK(hb2.arm_count == 0, "no arming when lead=0");
    CHECK(log_find(e2, 801) != NULL, "present still works without arming");

    /* 期限超過：許容100、900遅れて実行 → RES_LATE。定刻は RES_OK */
    static ev_t s3[3];
    s3[0] = mk(901, TK_ABS, 100, EV_MARK);
    s3[1] = mk(902, TK_ABS, 5000, EV_MARK);
    s3[2] = mk(903, TK_ABS, 5100, EV_END);
    const seq_desc_t seqs3[] = {
        { .seq_id = 1, .arb_prio = 1, .events = s3, .n_events = 3 },
    };
    host_backend_t hb3; host_backend_init(&hb3, 32, 1.0);
    backend_t be3 = host_backend_iface(&hb3);
    engine_t *e3 = engine_create(&be3, seqs3, 1, NULL, 0, REG_FULL, 1);
    engine_set_timing(e3, 100, 0);          /* late_tol = 100 */
    engine_start(e3, 0);
    host_backend_advance(&hb3, 1000);
    engine_step(e3);
    const exec_log_t *late = log_find(e3, 901);
    CHECK(late && late->result == RES_LATE && late->delay == 900,
          "late dispatch recorded as RES_LATE");
    run_until(&hb3, e3, 6000, 10);
    const exec_log_t *ok = log_find(e3, 902);
    CHECK(ok && ok->result == RES_OK, "on-time dispatch stays RES_OK");
}

/* A-3: 記録容量を超えたら log_overflow が立ち、実行総数と
 * 記録件数の乖離が engine_stats で読めること。EXECLOG の
 * 送出側（グルー）はこのフラグを見て乖離として扱う */
static void test_log_overflow(void)
{
    enum { N = ENGINE_LOG_MAX + 100 };
    static ev_t evs[N + 1];
    for (int i = 0; i < N; i++) {
        evs[i].ev_id = (uint32_t) (i + 1);
        evs[i].action = EV_IRQ_SET;
        evs[i].time_kind = TK_ABS;
        evs[i].time = (uint64_t) i;
        evs[i].aux = 0x0100;
    }
    evs[N].ev_id = (uint32_t) (N + 1);
    evs[N].action = EV_END;
    evs[N].time_kind = TK_ABS;
    evs[N].time = (uint64_t) N;
    seq_desc_t seqs[] = {
        { .seq_id = 1, .events = evs, .n_events = N + 1 },
    };
    host_backend_t hb; host_backend_init(&hb, 32, 1.0);
    backend_t be = host_backend_iface(&hb);
    engine_t *e = engine_create(&be, seqs, 1, NULL, 0, REG_FULL, 1);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    run_until(&hb, e, (uint64_t) N + 1000, 100);
    engine_stats_t st; engine_stats(e, &st);
    CHECK(st.executed == (uint64_t) (N + 1),
          "overflow: all events executed");
    CHECK(st.log_count == ENGINE_LOG_MAX,
          "overflow: log capped at capacity");
    CHECK(st.log_overflow, "overflow: flag set (A-3)");
    CHECK(engine_log_count(e) == ENGINE_LOG_MAX,
          "overflow: engine_log_count capped");
}

int main(void)
{
    test_log_overflow();
    test_arming_late();
    test_static_create();
    test_ordering();
    test_served_and_irq();
    test_branch_loop();
    test_arbitration();
    test_sync_ok();
    test_sync_timeout();
    test_sync_vanish();
    test_sync_deadlock();
    test_budget_progress();
    test_budget_count();
    test_time_wrap();
    test_buffer_validation();
    test_buffer_stale();
    test_buffer_lock_and_underrun();
    printf("engine_storage_size=%zu bytes (log capacity %d)\n",
           engine_storage_size(), ENGINE_LOG_MAX);
    printf("engine tests: pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
