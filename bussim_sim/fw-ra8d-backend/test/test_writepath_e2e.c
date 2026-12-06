/*
 * test_writepath_e2e.c - 書込み経路の結合試験（ホスト、2026-11-15）
 *
 * 実コードの経路を通す：
 *   ピン（モックFSPのPIDR）→ sim_app_write_word（＝書込みストローブ
 *   側の入口。取込み＋FIFO投入）→ engine_task の bus_txn_poll
 *   （組立・解釈・対応表・応答投入）→ エンジンの応答提示 →
 *   backend_ra8d の語駆動（モックのPODRで観測）
 *
 * 物理手順（HW-10：WR/CS0 のサイクル条件とストローブピンの対応）は
 * 未確定のため、本試験のストローブは「ピンに語が現れた時点で
 * sim_app_write_word を呼ぶ」ことに置き換えている。置き換えたのは
 * ストローブの発生源だけで、取込み以降は実コードである。
 *
 * W1 一致する要求（種別0xA・副指令0x42）→ 応答パケットがバスへ提示
 * W2 提示語列が定義した応答パケットと一致
 * W3 一致しない要求（副指令0x99）→ 記録のみ・応答なし
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#include "sim_app.h"
#include "backend_ra8d.h"
#include "bus_txn.h"

/* モックFSP（test/mock_fsp.c） */
typedef struct { uint16_t PODR, PDR, PIDR; } mock_port_t;
extern mock_port_t r_port1_obj, r_port3_obj, r_port6_obj, r_port10_obj;
extern uint32_t mock_gpt_counter;
extern void rd_irq_callback(void * args);
void mock_reset(void);

static int checks, failed;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
    failed++; printf("  FAIL: %s\n", msg); } } while (0)

/* ---------------- ピンへの語の提示（MPU側の書込みを模す） ---------------- */
static void pins_put(uint16_t addr, uint16_t data)
{
    r_port1_obj.PIDR = (uint32_t)(addr & 1u) << 12;          /* A0 = P112 */
    r_port3_obj.PIDR = (addr >> 1) & 0x1FFFu;                /* A1..A13 */
    r_port6_obj.PIDR = ((uint32_t)(data & 0x007Fu) << 1) |
                       ((uint32_t)(data & 0x7F00u) << 1);
    /* WR（bit10）は非活性で置く：本試験の書込みはピンのストローブ
     * ではなく sim_app_write_word 経由で届けるため */
    r_port10_obj.PIDR = (1u << 10) |
                        ((uint32_t)(data & 0x0080u) >> 7) |
                        ((uint32_t)(data & 0x8000u) >> 7);
}

static uint16_t driven_word(void)
{
    uint32_t p6 = r_port6_obj.PODR, pa = r_port10_obj.PODR;
    return (uint16_t) (((p6 >> 1) & 0x7Fu) | ((pa & 0x1u) << 7) |
                       (((p6 >> 9) & 0x7Fu) << 8) | ((pa & 0x100u) << 7));
}

/* ---------------- 時刻と RD を進めるポンプ ---------------- */
static volatile int s_pump_run;
static uint16_t s_driven[64];
static uint32_t s_n_driven;

static void * pump_main(void * arg)
{
    (void) arg;
    uint32_t last_edge = 0;
    while (s_pump_run) {
        mock_gpt_counter += 1200;                 /* 10µs 進める */
        backend_ra8d_status_t st;
        backend_ra8d_status(&st);
        if ((st.flag_state == 1 || st.flag_state == 2) &&
            mock_gpt_counter - last_edge >= 600u) {   /* RD 5µs 周期 */
            last_edge = mock_gpt_counter;
            if (s_n_driven < 64) s_driven[s_n_driven++] = driven_word();
            rd_irq_callback(NULL);
        }
        usleep(100);
    }
    return NULL;
}

static int wait_stats(uint32_t matched, uint32_t responded, int timeout_ms)
{
    for (int t = 0; t < timeout_ms; t += 10) {
        bus_txn_t * txn = sim_app_txn();
        if (txn->stats.matched >= matched && txn->stats.responded >= responded)
            return 1;
        usleep(10000);
    }
    return 0;
}

/* ---------------- 本体 ---------------- */
static uint8_t s_engine_storage[400 * 1024];
static uint16_t s_resp_region[4 * BUS_TXN_MAX_PKT_WORDS];
static ev_t s_evs[1];
static seq_desc_t s_descs[1];
static region_desc_t s_regions[1];

static const uint16_t RESP_PKT[7] =
    { 0xA001, 0x0042, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555 };

int main(void)
{
    mock_reset();

    /* 最小の表：END だけのシーケンス＋応答領域 */
    memset(s_evs, 0, sizeof(s_evs));
    s_evs[0].ev_id = 1; s_evs[0].time_kind = TK_ABS;
    s_evs[0].action = EV_END; s_evs[0].time = 60000000ull;
    memset(s_descs, 0, sizeof(s_descs));
    s_descs[0].seq_id = 1; s_descs[0].arb_prio = 10;
    s_descs[0].n_events = 1; s_descs[0].events = s_evs;
    memset(s_regions, 0, sizeof(s_regions));
    s_regions[0].id = BUS_TXN_RESP_REGION;
    s_regions[0].capacity_words = 4 * BUS_TXN_MAX_PKT_WORDS;
    s_regions[0].loaded_words = 4 * BUS_TXN_MAX_PKT_WORDS;
    s_regions[0].generation = 1; s_regions[0].owner_seq = -1;

    CHECK(sim_app_init(s_engine_storage, sizeof(s_engine_storage),
                       s_descs, 1, NULL, 0, s_regions, 1) == 0, "sim_app_init");
    /* 応答領域（領域7）をバックエンドへ登録（グルーの役割を代行）。
     * sim_app_init のバックエンド初期化で領域表が初期化されるため、
     * 登録は init の後に行う */
    backend_ra8d_region_define(BUS_TXN_RESP_REGION, s_resp_region,
                               4 * BUS_TXN_MAX_PKT_WORDS);
    backend_ra8d_region_set_loaded(BUS_TXN_RESP_REGION,
                                   4 * BUS_TXN_MAX_PKT_WORDS);
    CHECK(sim_app_load_table(s_descs, 1, s_regions, 1) == 0, "load_table");

    bus_txn_t * txn = sim_app_txn();
    CHECK(txn != NULL, "txn available");
    CHECK(bus_txn_define_packet(txn, 1, RESP_PKT, 7) == 0, "define packet");
    {
        bus_txn_rule_t rule; memset(&rule, 0, sizeof(rule));
        rule.kind = 0xA; rule.cmd_mask = 0xFF; rule.cmd_value = 0x42;
        rule.response_id = 1; rule.delay_counts = 0; rule.enabled = 1;
        bus_txn_set_rules(txn, &rule, 1);
    }

    s_pump_run = 1;
    pthread_t pump;
    pthread_create(&pump, NULL, pump_main, NULL);
    CHECK(sim_app_start(0) == 0, "sim_app_start");

    /* W1: 一致する要求 7語をストローブ経由で投入 */
    {
        uint16_t req[7] = { (uint16_t)((0xAu << 12) | 0x123u), 0x0042,
                            0, 0, 0, 0, 0 };
        for (int i = 0; i < 7; i++) {
            pins_put(0, req[i]);
            sim_app_write_word(0, req[i]);
            usleep(1000);
        }
    }
    CHECK(wait_stats(1, 1, 5000), "W1 matched and responded");
    CHECK(txn->stats.rx_total >= 1, "W1 rx_total >= 1");
    CHECK(txn->stats.fifo_dropped == 0, "W1 no fifo drops");

    /* W2: 提示語列が応答パケットと一致するまで待つ */
    {
        int ok = 0;
        for (int t = 0; t < 500 && !ok; t += 10) {
            if (s_n_driven >= 7) {
                ok = 1;
                for (int i = 0; i < 7; i++)
                    if (s_driven[i] != RESP_PKT[i]) ok = 0;
            }
            if (!ok) usleep(10000);
        }
        CHECK(ok, "W2 driven words equal response packet");
    }

    /* W3: 一致しない要求は記録のみ */
    {
        uint32_t resp_before = txn->stats.responded;
        uint16_t req[7] = { (uint16_t)((0xAu << 12) | 0x124u), 0x0099,
                            0, 0, 0, 0, 0 };
        for (int i = 0; i < 7; i++) {
            pins_put(0, req[i]);
            sim_app_write_word(0, req[i]);
            usleep(1000);
        }
        int seen = 0;
        for (int t = 0; t < 300; t += 10) {
            if (txn->stats.no_match >= 1) { seen = 1; break; }
            usleep(10000);
        }
        CHECK(seen, "W3 no_match counted");
        CHECK(txn->stats.responded == resp_before, "W3 no extra response");
    }

    sim_app_stop();
    s_pump_run = 0;
    pthread_join(pump, NULL);
    printf("writepath e2e: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
