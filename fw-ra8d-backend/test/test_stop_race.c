/*
 * test_stop_race.c -- 「実行中 STOP」の競合再現試験（監査 P-2）
 *
 * 目的：STOP 要求の受付後に、実行中の engine_step が完了する
 * ことを待たずに実行記録を確定すると、記録の件数と内容が
 * 最終状態と一致しないことを再現可能に示し、修正後は一致
 * することを確認する。
 *
 * 再現方法（決定的）：提示イベントの確定処理は backend の
 * R_GPT_Stop（開始タイマ取消）を経由する。モック FSP の
 * 遅延注入（mock_stop_delay_ms）でその呼出しを 300 ms
 * 眠らせると、engine_task は engine_step の実行中
 * （do_present の中、提示記録の追記前）に確定的に留まる。
 * これは実機で長い step に相当する状況をモック境界の遅延で
 * 作るもので、製品コードは変更していない。
 *
 * その状態で別スレッドから sim_app_stop を呼び、戻った直後に
 * グルーの EXECLOG 生成と同じ読み方（sim_app_engine() の
 * engine_log_count と記録列）でスナップショットを取り、
 * 滞留が落ち着いた後の最終状態と比較する。
 *
 * 修正前（r5）の期待結果：stop は即座に戻り（完了を待って
 * いない）、スナップショット後に提示記録が追記されるため
 * 件数が一致せず、同一イベントに FAULT と OK の2記録が
 * 残る（3 チェックが FAIL する）。
 * 修正後（r6）の期待結果：stop は step の完了を待ち、
 * スナップショットと最終状態が一致する（全チェック PASS）。
 *
 * ビルド（fw-ra8d-backend/ で）：
 *   gcc -std=c99 -Wall -Wextra -Werror -I test/mock \
 *     -I test/rtos_shim -I. -I../fw-engine -I../fw-txn \
 *     test/test_stop_race.c sim_app.c backend_ra8d.c \
 *     test/mock_fsp.c test/rtos_shim/freertos_shim.c \
 *     ../fw-txn/bus_txn.c ../fw-engine/engine.c -lm -pthread
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

#include "engine.h"
#include "backend_ra8d.h"
#include "sim_app.h"
#include "hal_data.h"    /* モック */

static int s_checks, s_failed;
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failed++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t s_storage[420 * 1024];
static uint16_t s_words[16];

static double now_ms(void)
{
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double) ts.tv_sec * 1000.0 + (double) ts.tv_nsec / 1e6;
}

static int wait_until(int (*pred)(void *), void *ctx, double timeout_ms)
{
    double t0 = now_ms();
    while (!pred(ctx)) {
        if (now_ms() - t0 > timeout_ms) return 0;
        usleep(1000);
    }
    return 1;
}
static int pred_timer_started(void *ctx)
{ (void) ctx; return mock_calls[MC_GPT_START] >= 2; }
static int pred_delay_seen(void *ctx)
{ (void) ctx; return mock_stop_delay_seen != 0; }

int main(void)
{
    printf("BusSim STOP race reproduction tests (mock FSP, delay injection)\n");

    /* イベント列：提示（時刻 120000 カウント = 1 ms）→ 終了。
     * 最初の step で提示がアーミングされ（開始タイマ登録）、
     * 時刻を進めた次の step で確定処理に入る */
    static ev_t evs[2];
    memset(evs, 0, sizeof(evs));
    evs[0].ev_id = 1; evs[0].action = EV_PRESENT;
    evs[0].time_kind = TK_ABS; evs[0].time = 120000;
    evs[0].region = 0; evs[0].offset = 0; evs[0].length = 7;
    evs[0].generation = 1;
    evs[1].ev_id = 2; evs[1].action = EV_END;
    evs[1].time_kind = TK_ABS; evs[1].time = 120000;
    static seq_desc_t desc;
    desc = (seq_desc_t) { .seq_id = 1, .arb_prio = 0, .events = evs,
                          .n_events = 2 };
    static region_desc_t region;
    region = (region_desc_t) { .id = 0, .capacity_words = 16,
                               .loaded_words = 16, .generation = 1,
                               .owner_seq = -1 };
    for (int i = 0; i < 16; i++) s_words[i] = (uint16_t) (0x1000 + i);

    mock_reset();
    if (sim_app_init(s_storage, sizeof(s_storage),
                     &desc, 1, NULL, 0, &region, 1) != 0) {
        printf("sim_app_init failed\n"); return 2;
    }
    backend_ra8d_region_define(0, s_words, 16);
    backend_ra8d_region_set_loaded(0, 16);
    if (sim_app_start(0) != 0) { printf("sim_app_start failed\n"); return 2; }

    /* step A：アーミング（開始タイマの Start 呼出し）まで待つ。
     * 初期化時の論理タイマ Start で既に 1 回数えられている */
    int armed = wait_until(pred_timer_started, NULL, 2000.0);
    CHECK(armed, "present armed by engine_step (start timer programmed)");

    /* 提示時刻へ進め、確定処理の R_GPT_Stop に 300 ms の
     * 遅延を一度だけ仕掛ける。step B はその間、提示記録の
     * 追記前に留まる */
    mock_gpt_counter = 120000;
    mock_stop_delay_ms = 300;
    int in_step = wait_until(pred_delay_seen, NULL, 2000.0);
    CHECK(in_step, "engine_step is in flight inside the present dispatch");

    /* STOP を要求する。受付と完了の区別は所要時間と、その後の
     * 記録の確定で見る */
    double t0 = now_ms();
    sim_app_stop();
    double dt = now_ms() - t0;

    /* 完了直後のスナップショット（EXECLOG 生成側の読み方） */
    engine_t *e = sim_app_engine();
    uint32_t n_snap = engine_log_count(e);
    static exec_log_t snap[16];
    for (uint32_t i = 0; i < n_snap && i < 16; i++)
        snap[i] = *engine_log(e, i);

    /* 滞留が全て落ち着くまで待って最終状態を取る */
    usleep(600 * 1000);
    uint32_t n_final = engine_log_count(e);

    CHECK(dt >= 150.0,
          "sim_app_stop waited out the in-flight step (%.0f ms)", dt);
    CHECK(n_snap == n_final,
          "record count fixed at stop completion (snap %u, final %u)",
          n_snap, n_final);
    int prefix_ok = (n_snap <= n_final);
    for (uint32_t i = 0; i < n_snap && prefix_ok; i++) {
        const exec_log_t *r = engine_log(e, i);
        if (r->ev_id != snap[i].ev_id || r->action != snap[i].action ||
            r->result != snap[i].result)
            prefix_ok = 0;
    }
    CHECK(prefix_ok, "snapshot records unchanged in the final log");
    int dup = 0;
    for (uint32_t i = 0; i < n_final && !dup; i++) {
        for (uint32_t j = i + 1; j < n_final; j++) {
            const exec_log_t *a = engine_log(e, i), *b = engine_log(e, j);
            if (a->ev_id == b->ev_id && a->action == b->action) dup = 1;
        }
    }
    CHECK(!dup, "no duplicate records for the same event in the final log");

    printf("== Summary: %d checks, %d failed (stop %.0f ms, snap %u, final %u)\n",
           s_checks, s_failed, dt, n_snap, n_final);
    return s_failed;
}
