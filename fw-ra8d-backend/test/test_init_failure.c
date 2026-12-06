/*
 * test_init_failure.c -- 初期化失敗の伝播（監査 P-3 の回帰）
 *
 * モック FSP に失敗を注入した状態で sim_app_init を呼び、
 * (a) -7 で失敗が伝播すること（エンジン・タスク生成へ
 * 進まないこと）、(b) 失敗の内訳が backend_ra8d_init_error
 * で識別できること、(c) 注入を解けば通常どおり初期化できる
 * ことを確認する。
 *
 * ビルド（fw-ra8d-backend/ で）：
 *   gcc -std=c99 -Wall -Wextra -Werror -I test/mock \
 *     -I test/rtos_shim -I. -I../fw-engine -I../fw-txn \
 *     test/test_init_failure.c sim_app.c backend_ra8d.c \
 *     test/mock_fsp.c test/rtos_shim/freertos_shim.c \
 *     ../fw-txn/bus_txn.c ../fw-engine/engine.c -lm -pthread
 */
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "backend_ra8d.h"
#include "sim_app.h"
#include "hal_data.h"    /* モック */

static int s_checks, s_failed;
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failed++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t s_storage[420 * 1024];

int main(void)
{
    printf("BusSim init failure propagation tests (mock FSP)\n");

    static ev_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.ev_id = 1; ev.action = EV_END; ev.time_kind = TK_NONE;
    static seq_desc_t desc;
    desc = (seq_desc_t) { .seq_id = 1, .arb_prio = 0, .events = &ev,
                          .n_events = 1 };
    static region_desc_t region;
    region = (region_desc_t) { .id = 0, .capacity_words = 16,
                               .loaded_words = 16, .generation = 1,
                               .owner_seq = -1 };

    /* 失敗注入：論理タイマの GPT Open を失敗させる */
    mock_reset();
    mock_fail_api = MC_GPT_OPEN;
    mock_fail_instance = 0;   /* モック ctrl id 0 = 論理タイマ */
    int rc = sim_app_init(s_storage, sizeof(s_storage),
                          &desc, 1, NULL, 0, &region, 1);
    CHECK(rc == -7, "sim_app_init returns -7 on backend init failure "
          "(got %d)", rc);
    CHECK(backend_ra8d_init_status() == MOCK_FAIL_ERR,
          "backend init status reports the FSP error (%d)",
          backend_ra8d_init_status());
    backend_ra8d_init_error_t er; backend_ra8d_init_error(&er);
    CHECK(er.failed == 1 && er.api == RA8D_INIT_API_OPEN &&
          er.instance == RA8D_INST_LOGIC_TIMER && er.err == MOCK_FAIL_ERR,
          "error state identifies api/instance/err (%d/%d/%d/%d)",
          er.failed, er.api, er.instance, er.err);

    /* 注入を解けば通常どおり初期化できる（成功経路は不変） */
    mock_reset();
    rc = sim_app_init(s_storage, sizeof(s_storage),
                      &desc, 1, NULL, 0, &region, 1);
    CHECK(rc == 0, "sim_app_init succeeds without injection (got %d)", rc);
    CHECK(backend_ra8d_init_status() == 0,
          "backend init status clear after success");

    printf("== Summary: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
