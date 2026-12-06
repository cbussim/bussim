/*
 * test_backend_ra8d.c -- RA8Dバックエンドのホスト結合試験
 *
 * GPT・ICUコールバックとエンジン／タスク境界を、モックFSP
 * （test/mock/）で検証する。実FSPでのターゲットビルドとは
 * 別物であり、電気的・時間的な実機特性は含まない。
 *
 * ビルド（fw-ra8d-backend/ で）：
 *   gcc -std=c99 -Wall -Wextra -Werror -I test/mock -I ../fw-engine \
 *     ../fw-engine/engine.c backend_ra8d.c test/mock_fsp.c \
 *     test/test_backend_ra8d.c -o test_backend_ra8d
 */
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "backend_ra8d.h"
#include "hal_data.h"    /* モック */
#include "iodefine.h"    /* モック */

/* バックエンドのコールバック（実機では sim_instances.h が宣言） */
void rd_irq_callback(external_irq_callback_args_t *p_args);
void hc_irq_callback(external_irq_callback_args_t *p_args);
void start_timer_callback(timer_callback_args_t *p_args);
void hc_resp_timer_callback(timer_callback_args_t *p_args);

static int s_checks, s_failed;
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failed++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint16_t driven_word(void)
{
    uint32_t p6 = r_port6_obj.PODR, pa = r_port10_obj.PODR;
    return (uint16_t) (((p6 >> 1) & 0x7Fu) | ((pa & 0x1u) << 7) |
                       (((p6 >> 9) & 0x7Fu) << 8) | ((pa & 0x100u) << 7));
}

static const uint16_t s_words[7] = { 0x0001, 0x0080, 0x0100, 0x8000, 0xFFFF, 0x5A5A, 0x1234 };
static uint16_t s_region_words[16];

static void setup(backend_ra8d_cfg_t *cfg)
{
    mock_reset();
    backend_ra8d_cfg_defaults(cfg);
    memcpy(s_region_words, s_words, sizeof(s_words));
}

static engine_t *make_engine(backend_t *be, const ev_t *evs, int n)
{
    static seq_desc_t seq;
    static region_desc_t reg;
    seq = (seq_desc_t) { .seq_id = 1, .arb_prio = 0, .events = evs, .n_events = n };
    reg = (region_desc_t) { .id = 0, .capacity_words = 16, .loaded_words = 16,
                            .generation = 1, .owner_seq = -1 };
    return engine_create(be, &seq, 1, NULL, 0, &reg, 1);
}

static ev_t mk_ev(uint32_t id, uint8_t action)
{
    ev_t e; memset(&e, 0, sizeof(e));
    e.ev_id = id; e.action = action; e.time_kind = TK_ABS;
    return e;
}

/* T1: 初期化で全インスタンスが開かれ、コールバックと有効化が行われる */
static void t1_init(void)
{
    printf("== T1 init: FSP instance open/callback/enable\n");
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    (void) be;
    CHECK(mock_calls[MC_GPT_OPEN] == 3, "GPT Open x3 (got %d)", mock_calls[MC_GPT_OPEN]);
    CHECK(mock_calls[MC_GPT_CALLBACKSET] == 3, "GPT CallbackSet x3 (got %d)", mock_calls[MC_GPT_CALLBACKSET]);
    CHECK(mock_calls[MC_ICU_OPEN] == 3, "ICU Open x3 (got %d)", mock_calls[MC_ICU_OPEN]);
    CHECK(mock_calls[MC_ICU_CALLBACKSET] == 3, "ICU CallbackSet x3 (got %d)", mock_calls[MC_ICU_CALLBACKSET]);
    CHECK(mock_calls[MC_ICU_ENABLE] == 3, "ICU Enable x3 (got %d)", mock_calls[MC_ICU_ENABLE]);
    CHECK(mock_last_period[2] == cfg.hc_pulse, "HC timer period = hc_pulse %u (got %u)",
          cfg.hc_pulse, mock_last_period[2]);
    printf("T1: %s\n", s_failed ? "FAIL" : "PASS");
}

/* T2: 提示→RD割込みで語が進み、最終語で完了カウンタが上がる */
static void t2_present_rd(void)
{
    printf("== T2 present + RD interrupt word advance + completion counter\n");
    int before = s_failed;
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);

    static ev_t evs[3];
    evs[0] = mk_ev(1, EV_PRESENT); evs[0].time = 0; evs[0].region = 0; evs[0].length = 7; evs[0].generation = 1;
    evs[1] = mk_ev(2, EV_WAIT_SERVED); evs[1].cond_val = 7;
    evs[2] = mk_ev(3, EV_END);
    engine_t *e = make_engine(&be, evs, 3);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    engine_step(e);

    backend_ra8d_status_t st; backend_ra8d_status(&st);
    CHECK(st.presents_started == 1, "present started");
    CHECK(driven_word() == s_words[0], "word0 pre-driven (%04x)", driven_word());
    CHECK((r_port6_obj.PDR & 0xFEFEu) != 0, "data pins are outputs during present");
    CHECK(backend_ra8d_completion_count() == 0, "no completion yet");

    external_irq_callback_args_t args = { NULL };
    for (int k = 1; k <= 7; k++)
    {
        mock_gpt_counter += 600;   /* 5 us at 120 MHz */
        rd_irq_callback(&args);
        if (k < 7)
            CHECK(driven_word() == s_words[k], "word%d driven (%04x)", k, driven_word());
    }
    CHECK(backend_ra8d_completion_count() == 1, "completion counter = 1 (got %u)",
          backend_ra8d_completion_count());
    CHECK((r_port6_obj.PDR & 0xFEFEu) == 0, "data pins back to input after completion");
    CHECK((r_port5_obj.PODR & (1u << 9)) != 0, "NOTIFY released (high, active-low)");

    engine_step(e);
    CHECK(engine_all_done(e), "engine completes after WAIT_SERVED releases");
    (void) e;
    printf("T2: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}

/* T3: HC要求→応答パルス→タイマで打ち切り */
static void t3_hc(void)
{
    printf("== T3 HC request/response pulse\n");
    int before = s_failed;
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    (void) be;
    int starts_before = mock_calls[MC_GPT_START];
    external_irq_callback_args_t args = { NULL };
    hc_irq_callback(&args);
    backend_ra8d_status_t st; backend_ra8d_status(&st);
    CHECK(st.hc_requests == 1, "hc_requests = 1");
    CHECK((r_port5_obj.PODR & (1u << 10)) != 0, "HC response pin asserted");
    CHECK(mock_calls[MC_GPT_START] > starts_before, "HC timer started");
    timer_callback_args_t targs = { TIMER_EVENT_CYCLE_END, NULL };
    hc_resp_timer_callback(&targs);
    CHECK((r_port5_obj.PODR & (1u << 10)) == 0, "HC response pin released by timer");
    printf("T3: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}

/* T4: アーミング→開始タイマ発火で自律開始（エンジンstepなし） */
static void t4_start_timer(void)
{
    printf("== T4 arming + start-timer autonomous start\n");
    int before = s_failed;
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);

    static ev_t evs[2];
    evs[0] = mk_ev(1, EV_PRESENT); evs[0].time = 100000; evs[0].region = 0; evs[0].length = 7; evs[0].generation = 1;
    evs[1] = mk_ev(2, EV_END);
    engine_t *e = make_engine(&be, evs, 2);
    engine_set_timing(e, 0, 240000);
    engine_start(e, 0);
    engine_step(e);   /* アーミングだけが行われる */

    backend_ra8d_status_t st; backend_ra8d_status(&st);
    CHECK(st.presents_started == 0, "not started before timer fires");
    CHECK(mock_last_period[1] == 100000, "start timer period = 100000 (got %u)", mock_last_period[1]);

    timer_callback_args_t targs = { TIMER_EVENT_CYCLE_END, NULL };
    start_timer_callback(&targs);   /* エンジンの step を介さず開始する */
    backend_ra8d_status(&st);
    CHECK(st.timer_starts == 1, "timer_starts = 1");
    CHECK(st.presents_started == 1, "present started by timer");
    CHECK(driven_word() == s_words[0], "word0 driven by timer start");

    external_irq_callback_args_t args = { NULL };
    for (int k = 0; k < 7; k++) { mock_gpt_counter += 600; rd_irq_callback(&args); }
    mock_gpt_counter = 100000;   /* 提示の予定時刻に到達させてから確定させる */
    engine_step(e);
    engine_step(e);   /* 提示完了の判定は次の step の先頭で行われる */
    CHECK(engine_all_done(e), "engine completes after timer-started present");
    (void) e;
    printf("T4: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}

/* T5: 読了が止まるとストールとして記録され、データは保持される。
 * ストール中も flag_state は SERVING (2) を維持し（相手側が RD を
 * 出し続けるための現行設計）、読みが再開すれば完了まで進む */
static void t5_stall(void)
{
    printf("== T5 stall detection (data retained)\n");
    int before = s_failed;
    backend_ra8d_cfg_t cfg; setup(&cfg);
    cfg.stall_timeout = 5000;
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);

    static ev_t evs[2];
    evs[0] = mk_ev(1, EV_PRESENT); evs[0].time = 0; evs[0].region = 0; evs[0].length = 7; evs[0].generation = 1;
    evs[1] = mk_ev(2, EV_END);
    engine_t *e = make_engine(&be, evs, 2);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    engine_step(e);

    external_irq_callback_args_t args = { NULL };
    for (int k = 0; k < 3; k++) { mock_gpt_counter += 600; rd_irq_callback(&args); }
    mock_gpt_counter += 10000;    /* ストール期限を超過 */
    backend_ra8d_poll();
    backend_ra8d_status_t st; backend_ra8d_status(&st);
    CHECK(st.flag_state == 2, "flag_state stays SERVING while stalled (got %d)", st.flag_state);
    CHECK(st.stall_events >= 1, "stall_events >= 1");
    CHECK((r_port6_obj.PDR & 0xFEFEu) != 0, "data retained (pins still output)");
    CHECK(driven_word() == s_words[3], "current word retained (%04x)", driven_word());

    /* ストール後に RD が再開すれば、残りの語が読まれて提示が完了する */
    for (int k = 0; k < 4; k++) { mock_gpt_counter += 600; rd_irq_callback(&args); }
    backend_ra8d_poll();
    backend_ra8d_status(&st);
    CHECK(st.presents_completed == 1, "present completes after resume");
    CHECK(st.flag_state == 0, "flag_state = EMPTY after completion (got %d)", st.flag_state);
    engine_step(e);
    engine_step(e);   /* 提示完了の判定は次の step の先頭で行われる */
    CHECK(engine_all_done(e), "engine completes after stall + resume");
    (void) e;
    printf("T5: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}


/* T6: 書込み取り込み（サンプリングと競合） */
static void t6_write_capture(void)
{
    printf("== T6 write capture (sample + conflict)\n");
    int before = s_failed;
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    (void) be;

    /* ADDR = 0x1555 (A0=1, A1..A13 = 0x0AAA), DATA = 0xBEEF を
     * ピン側 PIDR に置く（drive_word の逆写像） */
    r_port1_obj.PIDR = (1u << 12);
    r_port3_obj.PIDR = 0x0AAAu;
    uint16_t w = 0xBEEF;
    r_port6_obj.PIDR = ((uint32_t)(w & 0x007Fu) << 1) | ((uint32_t)(w & 0x7F00u) << 1);
    r_port10_obj.PIDR = ((uint32_t)(w & 0x0080u) >> 7) | ((uint32_t)(w & 0x8000u) >> 7);
    CHECK(backend_ra8d_sample_addr() == 0x1555, "addr sample (%04x)",
          backend_ra8d_sample_addr());
    CHECK(backend_ra8d_sample_data() == w, "data sample (%04x)",
          backend_ra8d_sample_data());
    uint16_t a = 0, d = 0;
    CHECK(backend_ra8d_write_capture(&a, &d) == 1 && a == 0x1555 && d == w,
          "capture succeeds while idle");
    backend_ra8d_status_t st; backend_ra8d_status(&st);
    CHECK(st.words_captured == 1, "words_captured counted");

    /* 提示中（駆動中）は競合として数え、取り込まない */
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);
    static ev_t evs[2];
    evs[0] = mk_ev(1, EV_PRESENT); evs[0].time = 0; evs[0].region = 0; evs[0].length = 7; evs[0].generation = 1;
    evs[1] = mk_ev(2, EV_END);
    backend_t be2;
    backend_ra8d_init(&cfg, &be2);
    (void) be2;
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);
    r_port10_obj.PIDR |= (1u << 10);   /* WR を非活性へ戻す（前半のデータ置きで落ちている） */
    engine_t * e = make_engine(&be2, evs, 2);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    engine_step(e);
    backend_ra8d_status(&st);
    CHECK(st.flag_state == 1, "READY (driving word0) for conflict test (got %d)",
          st.flag_state);
    CHECK(backend_ra8d_write_capture(&a, &d) == 0,
          "capture refused while driving");
    backend_ra8d_status(&st);
    CHECK(st.write_conflicts == 1, "write_conflicts counted");
    printf("T6: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}

/* T7: 初期化失敗の注入（監査 P-3 の回帰）。
 * 各 API を対象インスタンスで失敗させ、(a) 失敗が状態として
 * 識別できること（API 種別・対象・戻り値）、(b) 最初の失敗で
 * 初期化が打ち切られ、後続の呼出し回数が増えないことを確認
 * する。モックの ctrl id は 0=論理GPT、1=開始GPT、2=HC GPT、
 * 3=RD IRQ、4=HC IRQ、5=WR IRQ。エラー状態の instance は
 * RA8D_INST_*（論理タイマ=0、HCタイマ=1、開始タイマ=2、
 * RD=3、HC=4）で、モック id とは対応が異なる点に注意 */
static void t7_one(int api, int mock_inst, int want_api, int want_inst,
                   const int want[8], const char * tag)
{
    backend_ra8d_cfg_t cfg; setup(&cfg);
    mock_fail_api = api;
    mock_fail_instance = mock_inst;
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    (void) be;
    CHECK(backend_ra8d_init_status() == MOCK_FAIL_ERR,
          "T7 %s: init status reports failure (%d)", tag,
          backend_ra8d_init_status());
    backend_ra8d_init_error_t er; backend_ra8d_init_error(&er);
    CHECK(er.failed == 1 && er.api == want_api &&
          er.instance == want_inst && er.err == MOCK_FAIL_ERR,
          "T7 %s: error state api=%d inst=%d err=%d (want %d/%d/%d)",
          tag, er.api, er.instance, er.err, want_api, want_inst,
          MOCK_FAIL_ERR);
    static const int idx[8] = { MC_GPT_OPEN, MC_GPT_START, MC_GPT_STOP,
        MC_GPT_PERIODSET, MC_GPT_CALLBACKSET, MC_ICU_OPEN,
        MC_ICU_ENABLE, MC_ICU_CALLBACKSET };
    int ok = 1;
    for (int i = 0; i < 8; i++) if (mock_calls[idx[i]] != want[i]) ok = 0;
    CHECK(ok, "T7 %s: calls after failure suppressed "
          "(open=%d start=%d stop=%d period=%d cb=%d iopen=%d ien=%d icb=%d)",
          tag, mock_calls[MC_GPT_OPEN], mock_calls[MC_GPT_START],
          mock_calls[MC_GPT_STOP], mock_calls[MC_GPT_PERIODSET],
          mock_calls[MC_GPT_CALLBACKSET], mock_calls[MC_ICU_OPEN],
          mock_calls[MC_ICU_ENABLE], mock_calls[MC_ICU_CALLBACKSET]);
}

static void t7_init_failure(void)
{
    printf("== T7 init failure injection (P-3)\n");
    int before = s_failed;
    /* 呼出し回数の期待値：Open, Start, Stop, PeriodSet,
     * CallbackSet, ICU Open, ICU Enable, ICU CallbackSet の順 */
    static const int c_open_logic[8]  = { 1, 0, 0, 0, 0, 0, 0, 0 };
    static const int c_cb_logic[8]    = { 1, 0, 0, 0, 1, 0, 0, 0 };
    static const int c_start_logic[8] = { 1, 1, 0, 0, 1, 0, 0, 0 };
    static const int c_period_hc[8]   = { 2, 1, 0, 1, 2, 0, 0, 0 };
    static const int c_open_rd[8]     = { 3, 1, 0, 1, 3, 1, 0, 0 };
    static const int c_enable_hc[8]   = { 3, 1, 0, 1, 3, 2, 2, 2 };
    static const int c_enable_wr[8]   = { 3, 1, 0, 1, 3, 3, 3, 3 };
    t7_one(MC_GPT_OPEN, 0, RA8D_INIT_API_OPEN, RA8D_INST_LOGIC_TIMER,
           c_open_logic, "GPT Open @logic");
    t7_one(MC_GPT_CALLBACKSET, 0, RA8D_INIT_API_CALLBACKSET,
           RA8D_INST_LOGIC_TIMER, c_cb_logic, "GPT CallbackSet @logic");
    t7_one(MC_GPT_START, 0, RA8D_INIT_API_START, RA8D_INST_LOGIC_TIMER,
           c_start_logic, "GPT Start @logic");
    t7_one(MC_GPT_PERIODSET, 2, RA8D_INIT_API_PERIODSET, RA8D_INST_HC_TIMER,
           c_period_hc, "GPT PeriodSet @hc");
    t7_one(MC_ICU_OPEN, 3, RA8D_INIT_API_OPEN, RA8D_INST_EXT_IRQ_RD,
           c_open_rd, "ICU Open @rd");
    t7_one(MC_ICU_ENABLE, 4, RA8D_INIT_API_ENABLE, RA8D_INST_EXT_IRQ_HC,
           c_enable_hc, "ICU Enable @hc");
    t7_one(MC_ICU_ENABLE, 5, RA8D_INIT_API_ENABLE, RA8D_INST_EXT_IRQ_WR,
           c_enable_wr, "ICU Enable @wr");
    /* 成功時は状態が消え、全呼出しが行われる */
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    (void) be;
    backend_ra8d_init_error_t er; backend_ra8d_init_error(&er);
    CHECK(backend_ra8d_init_status() == 0 && er.failed == 0,
          "T7 success: status 0, error state clear");
    CHECK(mock_calls[MC_GPT_OPEN] == 3 && mock_calls[MC_GPT_START] == 1 &&
          mock_calls[MC_GPT_PERIODSET] == 1 &&
          mock_calls[MC_GPT_CALLBACKSET] == 3 &&
          mock_calls[MC_ICU_OPEN] == 3 && mock_calls[MC_ICU_ENABLE] == 3 &&
          mock_calls[MC_ICU_CALLBACKSET] == 3,
          "T7 success: full call sequence unchanged");
    printf("T7: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}

/* T8: FLAG状態機械（READY）と使用権の順序（rt-engine-design §5）。
 * (a) 開始直後は READY (1) で FLAG が立ち、先頭語の RD で SERVING (2)
 *     へ移り、完了で EMPTY (0) へ戻る。
 * (b) 開始時に相手が書込み中（WR アクティブ）なら、宣言を取り下げて
 *     駆動せず、claim_defers に数える。WR が戻れば poll の再試行で
 *     保持したデータのまま開始する */
static void t8_ready_and_claim(void)
{
    printf("== T8 FLAG state machine (READY) + claim order\n");
    int before = s_failed;
    backend_ra8d_cfg_t cfg; setup(&cfg);
    backend_t be;
    backend_ra8d_init(&cfg, &be);
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);

    static ev_t evs[2];
    evs[0] = mk_ev(1, EV_PRESENT); evs[0].time = 0; evs[0].region = 0; evs[0].length = 7; evs[0].generation = 1;
    evs[1] = mk_ev(2, EV_END);
    engine_t *e = make_engine(&be, evs, 2);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    engine_step(e);

    backend_ra8d_status_t st; backend_ra8d_status(&st);
    CHECK(st.presents_started == 1, "T8a present started");
    CHECK(st.flag_state == 1, "T8a flag_state = READY after start (got %d)", st.flag_state);
    CHECK((r_port5_obj.PODR & (1u << 9)) == 0, "T8a NOTIFY asserted in READY");
    CHECK(driven_word() == s_words[0], "T8a word0 driven in READY");

    external_irq_callback_args_t args = { NULL };
    mock_gpt_counter += 600;
    rd_irq_callback(&args);
    backend_ra8d_status(&st);
    CHECK(st.flag_state == 2, "T8a flag_state = SERVING after first RD (got %d)", st.flag_state);
    for (int k = 0; k < 6; k++) { mock_gpt_counter += 600; rd_irq_callback(&args); }
    backend_ra8d_status(&st);
    CHECK(st.presents_completed == 1, "T8a present completed");
    CHECK(st.flag_state == 0, "T8a flag_state = EMPTY after completion (got %d)", st.flag_state);
    (void) e;

    /* (b) 書込み中の開始遅延 */
    setup(&cfg);
    backend_ra8d_init(&cfg, &be);
    backend_ra8d_region_define(0, s_region_words, 16);
    backend_ra8d_region_set_loaded(0, 16);
    r_port10_obj.PIDR &= (uint16_t) ~(1u << 10);   /* WR アクティブ（相手が書込み中） */
    e = make_engine(&be, evs, 2);
    engine_set_timing(e, 0, 0);
    engine_start(e, 0);
    engine_step(e);
    backend_ra8d_status(&st);
    CHECK(st.presents_started == 0, "T8b start deferred while WR active");
    CHECK(st.claim_defers == 1, "T8b claim_defers = 1 (got %u)", st.claim_defers);
    CHECK((r_port5_obj.PODR & (1u << 9)) != 0, "T8b NOTIFY withdrawn while deferred");
    CHECK((r_port6_obj.PDR & 0xFEFEu) == 0, "T8b data pins stay input while deferred");
    CHECK(st.flag_state == 0, "T8b flag_state stays EMPTY while deferred (got %d)", st.flag_state);

    r_port10_obj.PIDR |= (1u << 10);   /* WR 非活性へ（書込み終了） */
    backend_ra8d_poll();
    backend_ra8d_status(&st);
    CHECK(st.presents_started == 1, "T8b deferred start runs from poll");
    CHECK(st.flag_state == 1, "T8b flag_state = READY after deferred start (got %d)", st.flag_state);
    CHECK(driven_word() == s_words[0], "T8b word0 driven after deferred start");
    for (int k = 0; k < 7; k++) { mock_gpt_counter += 600; rd_irq_callback(&args); }
    backend_ra8d_status(&st);
    CHECK(st.presents_completed == 1, "T8b present completes after deferred start");
    (void) e;
    printf("T8: %s\n", (s_failed == before) ? "PASS" : "FAIL");
}

int main(void)
{
    printf("BusSim RA8D backend host integration tests (mock FSP)\n");
    t1_init(); t2_present_rd(); t3_hc(); t4_start_timer(); t5_stall(); t6_write_capture();
    t7_init_failure(); t8_ready_and_claim();
    printf("== Summary: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
