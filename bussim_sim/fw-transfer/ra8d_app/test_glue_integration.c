/*
 * test_glue_integration.c - PC・LAN・RA8D 統合のホスト結合試験
 *
 * 装置側一式（アプリ核＋構築器＋グルー＋sim_app＋RA8D
 * バックエンド）をモック FSP と FreeRTOS シムの上で動かし、
 * PC 側は実フレームを UDP ループバックで送る。相手（MPU）の
 * RD はモック相手が模擬する（実機相当 5 µs/語 ×1.2 = 6 µs/語、
 * 下記の環境条件を参照）。
 *
 * 時刻条件（実機の形に合わせた直列駆動）：装置側は単一
 * スレッドで、1 ms ティックごとに「受信投入→時刻前進→
 * glue_poll」の順で回す（実機の shim_rx_task と同じ順序）。
 * 時計は 64bit カウンタを 1 ティック = 120,000 カウント
 * （1 ms、120 カウント/µs）ずつ進め、実時間には結び付け
 * ない。環境側の遅延（相手の RD 間隔、フレーム間隔）は
 * 実機相当の 1.2 倍に寄せる（ENV_HARSH_NUM/DEN）。試験
 * 対象（DUT）の定数は変えない。VM で通ることが実機でも
 * 通る根拠になるのは、この形（構造は実機と同じ、環境は
 * 実機より悪い）のときだけである。
 *
 * 媒体について：本実行環境では UDP の送信が OS に禁止
 * されているため、媒体だけをインプロセスのフレームポンプ
 * （設計上の媒体境界＝udp_io／FSP イーサと同位置）に
 * 置き換える。アプリ核・構築器・グルー・統合層・エンジン・
 * バックエンドは実物を使う。UDP 往復そのものは段階5で
 * 確認済みの資産であり、本試験の対象外とする。
 *
 * Phase 1：小シナリオの投入→実行→EXECLOG 回収。件数・
 *   イベント列・結果をホスト実行（seq_run）の正本と照合。
 * Phase 2：長シナリオへ STOP を送り、部分記録が回収でき、
 *   終端の総数が受信件数と一致することを確認。
 * Phase 3：Phase 1 の再実行で結果が再現すること。
 */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "../seqwire.h"
#include "../seq_codec.h"
#include "../seqgen.h"
#include "../seq_sender.h"
#include "../table_builder.h"
#include "../seq_run.h"
#include "ra8d_sim_app.h"
#include "../../fw-ra8d-backend/backend_ra8d.h"
#include "../../fw-ra8d-backend/sim_app.h"

/* グルー（RA8D_FSP_GLUE 有効でコンパイルする） */
void glue_init(void);
void glue_rx_frame(const uint8_t * frame, uint32_t len);
void glue_poll(void);
typedef struct { int running; int table_loaded; uint32_t sink_records;
                 int sink_diverged; int64_t start_delay; } glue_status_t;
void glue_status(glue_status_t * out);

/* モック FSP の時計 */
extern uint32_t mock_gpt_counter;
extern void rd_irq_callback(void * p_args);

/* モックのポート（fw-ra8d-backend/test/mock の iodefine.h と同じ並び）。
 * WR（PORT10 bit10）の非活性を置くために使う */
typedef struct { volatile uint16_t PODR, PDR, PIDR; } glue_mock_port_t;
extern glue_mock_port_t r_port10_obj;

static int s_checks, s_failed;
#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failed++; \
    printf("  FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------- 装置側の媒体（フレームポンプ） ----------------
 * PC→装置、装置→PC の2本のキュー。媒体境界の置き換えであり、
 * 運ぶのは完全なフレーム列そのもの */
typedef struct {
    uint8_t data[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    uint32_t len;
} frame_slot_t;
#define PUMP_CAP 512
static frame_slot_t s_pump_down[PUMP_CAP];  /* PC -> device */
static uint32_t s_pump_down_head, s_pump_down_tail;
static frame_slot_t s_pump_up[PUMP_CAP];    /* device -> PC */
static uint32_t s_pump_up_head, s_pump_up_tail;
static pthread_mutex_t s_pump_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t s_peer_token;

static int pump_push(frame_slot_t * q, uint32_t * head, uint32_t * tail,
                     const uint8_t * frame, uint32_t len)
{
    pthread_mutex_lock(&s_pump_lock);
    uint32_t next = (*head + 1) % PUMP_CAP;
    if (next == *tail) { pthread_mutex_unlock(&s_pump_lock); return -1; }
    memcpy(q[*head].data, frame, len);
    q[*head].len = len;
    *head = next;
    pthread_mutex_unlock(&s_pump_lock);
    return 0;
}
static int pump_pop(frame_slot_t * q, uint32_t * head, uint32_t * tail,
                    uint8_t * out, uint32_t * len_out)
{
    pthread_mutex_lock(&s_pump_lock);
    if (*tail == *head) { pthread_mutex_unlock(&s_pump_lock); return -1; }
    memcpy(out, q[*tail].data, q[*tail].len);
    *len_out = q[*tail].len;
    *tail = (*tail + 1) % PUMP_CAP;
    pthread_mutex_unlock(&s_pump_lock);
    return 0;
}

int glue_udp_send(const uint8_t * frame, uint32_t len)
{
    return pump_push(s_pump_up, &s_pump_up_head, &s_pump_up_tail,
                     frame, len);
}
uint32_t glue_last_peer_token(void) { return s_peer_token; }

/* ---------------- 装置側の直列駆動と時計 ----------------
 * 実機では受信と glue_poll が shim_rx_task の単一タスクで
 * 直列に回る。本ハーネスも並行スレッドで装置側を駆動せず、
 * ティック単位の直列駆動に統一する。時計はハーネス所有の
 * 64bit カウンタ（実機の GPT 64bit 読みと同じ形）で、
 * 1 ティック = 120,000 カウント（1 ms）ずつ進める。
 * モック FSP の 32bit カウンタ（バックエンドの提示タイミング
 * 用）も同じ歩幅で追随させる。 */

/* 環境の厳しさ：環境側の遅延は実機相当 ×ENV_HARSH_NUM/DEN
 * （= 1.2 倍）。DUT の定数（失効時間など）は変えない。 */
#define ENV_HARSH_NUM 6
#define ENV_HARSH_DEN 5
#define ENV_SCALE(x) (((uint64_t) (x) * ENV_HARSH_NUM) / ENV_HARSH_DEN)
/* 相手（MPU）の RD 間隔：実機相当 600 カウント（5 µs/語）×1.2 */
#define ENV_PEER_INTERVAL_COUNTS ((uint64_t) ENV_SCALE(600u))
/* 送信フレーム間隔：旧ハーネスの 200 µs（24,000 カウント）は
 * 実機の数値ではなくハーネスの都合値だった。同じ値を 1.2 倍
 * した 28,800 カウントを、選択として明記して使う */
#define ENV_FRAME_GAP_COUNTS ((uint64_t) ENV_SCALE(24000u))
#define TICK_COUNTS 120000u    /* 1 ms at 120 counts/us */

static uint64_t s_clock_counts;   /* グルーの時計（64bit） */
static uint64_t s_last_edge;      /* 相手の最終 RD エッジ（同ドメイン） */

uint64_t glue_now_counts(void) { return s_clock_counts; }

/* 決定的ケース用：時計を直接置く（モック FSP 側も同期させる） */
static void set_clock(uint64_t v)
{
    s_clock_counts = v;
    mock_gpt_counter = (uint32_t) v;
    s_last_edge = v;
}

/* 時刻を counts だけ進める。相手の RD エッジは、到来した
 * カウンタで都度発火させる（間隔ごとに区切って進める） */
static void advance_time(uint64_t counts)
{
    uint64_t target = s_clock_counts + counts;
    for (;;) {
        backend_ra8d_status_t st; backend_ra8d_status(&st);
        if ((st.flag_state == 1 || st.flag_state == 2) &&
            (s_clock_counts - s_last_edge) >= ENV_PEER_INTERVAL_COUNTS) {
            s_last_edge = s_clock_counts;
            rd_irq_callback(NULL);
            continue;
        }
        if (s_clock_counts >= target) break;
        uint64_t step = target - s_clock_counts;
        if (st.flag_state == 1 || st.flag_state == 2) {
            uint64_t remain = ENV_PEER_INTERVAL_COUNTS
                            - (s_clock_counts - s_last_edge);
            if (step > remain) step = remain;
        }
        s_clock_counts += step;
        mock_gpt_counter += (uint32_t) step;
    }
}

/* 装置側の 1 ティック（実機タスクと同じ順序）：
 * 届いているフレームを全部投入し、時刻を 1 ms 進め、
 * glue_poll を1回呼ぶ */
static void device_tick(void)
{
    static uint8_t buf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    uint32_t len = 0;
    while (pump_pop(s_pump_down, &s_pump_down_head, &s_pump_down_tail,
                    buf, &len) == 0) {
        s_peer_token = 0xC0FFEEu;
        glue_rx_frame(buf, len);
    }
    advance_time(TICK_COUNTS);
    glue_poll();
    /* シム内部のタスク（記録タスク等）は壁時計で動くため、
     * 排出の機会を与える。これは時刻条件ではない */
    usleep(200);
}

static void drive_ticks(uint64_t n)
{
    for (uint64_t i = 0; i < n; i++) device_tick();
}

/* ---------------- PC 側 ---------------- */
#define MAX_FRAMES 4096
static uint8_t s_frames[MAX_FRAMES][SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
static uint32_t s_frame_len[MAX_FRAMES];
static uint32_t s_n_frames;
static int mem_sink(void * ctx, const uint8_t * frame, uint32_t len)
{
    (void) ctx;
    if (s_n_frames >= MAX_FRAMES || len > sizeof(s_frames[0])) return -1;
    memcpy(s_frames[s_n_frames], frame, len);
    s_frame_len[s_n_frames] = len;
    s_n_frames++;
    return 0;
}

static void pc_send_frame(const uint8_t * frame, uint32_t len)
{
    while (pump_push(s_pump_down, &s_pump_down_head, &s_pump_down_tail,
                     frame, len) != 0)
        device_tick();   /* ポンプが満杯の間は装置側を進めて空ける */
}

#define MAX_RECS 8192
static exec_log_t s_recs[MAX_RECS];
static uint32_t collect_execlog(double timeout_s, uint32_t * terminator_total)
{
    uint32_t got = 0, total = 0xFFFFFFFFu;
    /* 待ちの予算は装置ティック数（1 ティック = 1 ms）で数える。
     * キューが空のときにだけ装置を1ティック進める */
    uint64_t budget = (uint64_t) (timeout_s * 1000.0);
    static uint8_t buf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    for (;;) {
        uint32_t n = 0;
        if (pump_pop(s_pump_up, &s_pump_up_head, &s_pump_up_tail,
                     buf, &n) != 0) {
            if (budget == 0) break;
            budget--;
            device_tick();
            continue;
        }
        uint8_t type; const uint8_t * pl; uint32_t plen, consumed;
        if (seq_frame_parse(buf, n, &type, &pl, &plen, &consumed) != 0)
            continue;
        if (type != SEQ_TYPE_EXECLOG || plen < 6) continue;
        uint32_t idx = seq_get_u32(pl + 0);
        uint16_t cnt = seq_get_u16(pl + 4);
        if (cnt == 0) { total = idx; break; }   /* 終端：総件数 */
        for (uint32_t i = 0; i < cnt && idx + i < MAX_RECS; i++) {
            seq_logrec_unpack(pl + 6 + i * SEQ_LOGREC_SIZE, &s_recs[idx + i]);
            if (idx + i + 1 > got) got = idx + i + 1;
        }
    }
    if (terminator_total) *terminator_total = total;
    return got;
}

/* 集計フレーム（EXECLOG 終端の直後）を回収する。届かなければ 0 */
static int collect_logsummary(double timeout_s,
                              engine_log_summary_t * sm, int * tier3)
{
    uint64_t budget = (uint64_t) (timeout_s * 1000.0);
    static uint8_t buf[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD];
    for (;;) {
        uint32_t n = 0;
        if (pump_pop(s_pump_up, &s_pump_up_head, &s_pump_up_tail,
                     buf, &n) != 0) {
            if (budget == 0) return 0;
            budget--;
            device_tick();
            continue;
        }
        uint8_t type; const uint8_t * pl; uint32_t plen, consumed;
        if (seq_frame_parse(buf, n, &type, &pl, &plen, &consumed) != 0)
            continue;
        if (type != SEQ_TYPE_LOGSUM || plen < SEQ_LOGSUM_SIZE) continue;
        seq_logsum_unpack(pl, sm, tier3);
        return 1;
    }
}

/* フレーム列を作って tb で正本化し、seq_run で黄金記録を作る */
static uint32_t build_golden(const seqgen_cfg_t * cfg, exec_log_t * golden,
                             uint32_t cap)
{
    seqgen_out_t gen; memset(&gen, 0, sizeof(gen));
    uint32_t max_msgs = cfg->n_targets * cfg->replies_per * 2u + 64u;
    gen.events_cap = max_msgs * 2u + 256u;
    gen.words_cap = max_msgs * cfg->words_per_msg + 64u;
    gen.events = (ev_t *) malloc(sizeof(ev_t) * gen.events_cap);
    gen.words = (uint16_t *) malloc(sizeof(uint16_t) * gen.words_cap);
    if (seqgen_generate(cfg, &gen) != 0) { printf("seqgen failed\n"); exit(2); }
    s_n_frames = 0;
    if (seq_send_all(mem_sink, NULL, &gen, NULL, NULL) != 0) {
        printf("send_all failed\n"); exit(2);
    }
    static ev_t evb[8192]; static uint16_t wb[40000];
    static tb_t tb; tb_init(&tb, evb, 8192, wb, 40000);
    for (uint32_t i = 0; i < s_n_frames; i++) {
        /* START は構築器にも通す（CRC 照合のため） */
        (void) tb_frame(&tb, s_frames[i], s_frame_len[i]);
    }
    seq_runner_t runner;
    if (seq_runner_exec(&runner, &tb, 7.0 / 50.0, 20000000u) != 0) {
        printf("golden run failed\n"); exit(2);
    }
    uint32_t n = engine_log_count(runner.eng);
    if (n > cap) n = cap;
    for (uint32_t i = 0; i < n; i++) golden[i] = *engine_log(runner.eng, i);
    free(gen.events); free(gen.words);
    return n;
}

static void send_all_frames(void)
{
    for (uint32_t i = 0; i < s_n_frames; i++) {
        pc_send_frame(s_frames[i], s_frame_len[i]);
        /* フレーム間隔（環境側）：時刻だけを進める。投入と
         * ポーリングは次のティックで行う */
        advance_time(ENV_FRAME_GAP_COUNTS);
    }
}

static uint32_t s_n_recs_got;
static void compare_with_golden(const exec_log_t * golden, uint32_t gn,
                                const char * tag)
{
    CHECK(s_n_recs_got == gn, "%s: record count %u == golden %u",
          tag, s_n_recs_got, gn);
    uint32_t lim = s_n_recs_got < gn ? s_n_recs_got : gn;
    /* 照合の前提（2026-11-15 診断で確定）：並行シーケンス間の
     * 記録の前後関係は、完了カウンタのポーリング（方式(a)）と
     * スレッドの進み方で変わり得るため、実行順そのものは
     * 照合しない。照合するのは (1) 記録の集合（ev_id×action の
     * 多重集合）が黄金記録と一致すること、(2) 各シーケンスの
     * 中での順序が保たれること、(3) 結果の集合が一致すること
     * （RES_LATE は RES_OK の代わりとして許容する）。 */
    static uint8_t g_used[MAX_RECS];
    memset(g_used, 0, sizeof(g_used));
    uint32_t set_match = 0;
    for (uint32_t i = 0; i < lim; i++) {
        for (uint32_t j = 0; j < gn; j++) {
            if (g_used[j]) continue;
            if (golden[j].ev_id == s_recs[i].ev_id &&
                golden[j].action == s_recs[i].action) {
                g_used[j] = 1; set_match++; break;
            }
        }
    }
    CHECK(set_match == lim, "%s: ev/action record set matches (%u/%u)",
          tag, set_match, lim);
    /* シーケンス内順序：黄金記録の各 seq ごとの部分列と、
     * 受信記録の同じ seq の部分列が一致すること */
    int order_ok = 1;
    for (uint32_t sq = 0; sq < 256 && order_ok; sq++) {
        uint32_t gi = 0, ri = 0;
        for (;;) {
            while (gi < gn && golden[gi].seq_id != sq) gi++;
            while (ri < lim && s_recs[ri].seq_id != sq) ri++;
            if (gi >= gn && ri >= lim) break;
            if (gi >= gn || ri >= lim) { order_ok = 0; break; }
            if (golden[gi].ev_id != s_recs[ri].ev_id ||
                golden[gi].action != s_recs[ri].action) {
                order_ok = 0; break;
            }
            gi++; ri++;
        }
    }
    CHECK(order_ok, "%s: per-sequence order preserved", tag);
    static uint8_t r_used[MAX_RECS];
    memset(r_used, 0, sizeof(r_used));
    uint32_t res_match = 0;
    for (uint32_t i = 0; i < lim; i++) {
        for (uint32_t j = 0; j < gn; j++) {
            if (r_used[j]) continue;
            if (golden[j].ev_id == s_recs[i].ev_id &&
                golden[j].action == s_recs[i].action &&
                (golden[j].result == s_recs[i].result ||
                 (s_recs[i].result == RES_LATE &&
                  golden[j].result == RES_OK))) {
                r_used[j] = 1; res_match++; break;
            }
        }
    }
    CHECK(res_match == lim, "%s: results match as a set (late tolerated) (%u/%u)",
          tag, res_match, lim);
}

static exec_log_t s_golden[MAX_RECS];

int main(void)
{
    printf("BusSim glue integration tests (host, frame-pump media)\n");

    /* 装置側の起動：sim_app（ブート表）→ グルー */
    static uint8_t storage[420 * 1024];
    static uint16_t boot_words[16];
    static ev_t boot_ev[1];
    boot_ev[0].ev_id = 1; boot_ev[0].action = EV_END;
    static seq_desc_t boot_desc; static region_desc_t boot_region;
    boot_desc.seq_id = 1; boot_desc.events = boot_ev; boot_desc.n_events = 1;
    boot_region.id = 0; boot_region.capacity_words = 16;
    boot_region.loaded_words = 16; boot_region.generation = 1;
    boot_region.owner_seq = -1;
    if (sim_app_init(storage, sizeof(storage), &boot_desc, 1, NULL, 0,
                     &boot_region, 1) != 0) { printf("sim_app_init failed\n"); return 2; }
    /* 本試験の相手モデルは WR を駆動しない。ピンは非活性（High）に
     * 置く（未設定だと 0＝書込み中と読まれ、全ての提示が遅延する） */
    r_port10_obj.PIDR |= (1u << 10);
    backend_ra8d_region_define(0, boot_words, 16);
    glue_init();
    set_clock(0);

    /* ---- Phase 1 ---- */
    printf("== P1 scenario -> run -> execlog\n");
    int before = s_failed;
    seqgen_cfg_t cfg; seqgen_default_cfg(&cfg);
    cfg.n_targets = 5; cfg.replies_per = 2; cfg.words_per_msg = 7;
    cfg.scan_us = 300000; cfg.seed = 20261114ull;
    uint32_t gn = build_golden(&cfg, s_golden, MAX_RECS);
    send_all_frames();
    uint32_t term = 0;
    s_n_recs_got = collect_execlog(12.0, &term);
    CHECK(term == s_n_recs_got, "P1: terminator total %u == received %u",
          term, s_n_recs_got);
    compare_with_golden(s_golden, gn, "P1");
    {
        engine_log_summary_t sm; int t3 = -1;
        int got_sum = collect_logsummary(3.0, &sm, &t3);
        CHECK(got_sum == 1, "P1: logsummary frame received");
        if (got_sum) {
            CHECK(sm.total == gn,
                  "P1: logsummary total %u == golden %u", sm.total, gn);
            CHECK(sm.abnormal_detail_dropped == 0,
                  "P1: logsummary dropped == 0");
            CHECK(t3 == 0, "P1: logsummary tier3 == 0 (legacy run)");
        }
    }
    glue_status_t gst; glue_status(&gst);
    CHECK(gst.sink_diverged == 0, "P1: record sink stream complete");
    CHECK(gst.start_delay >= 0, "P1: start delay measured (%lld)",
          (long long) gst.start_delay);
    printf("P1: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* ---- Phase 2: STOP ---- */
    printf("== P2 STOP mid-run -> partial execlog\n");
    before = s_failed;
    seqgen_cfg_t cfg2; seqgen_default_cfg(&cfg2);
    cfg2.n_targets = 5; cfg2.replies_per = 3; cfg2.words_per_msg = 7;
    cfg2.scan_us = 3000000; cfg2.seed = 20261114ull;
    uint32_t gn2 = build_golden(&cfg2, s_golden, MAX_RECS);
    send_all_frames();
    /* 「実行途中」は進行量で作る：記録が一定数流れたら
     * STOP を送る。待ちは装置ティックで進める（予算は
     * 旧来の安全側打ち切り 10 秒 = 10,000 ティック） */
    {
        uint64_t budget = 10000;
        for (;;) {
            glue_status_t gs2; glue_status(&gs2);
            if (gs2.sink_records >= 40) break;
            if (budget == 0) break;   /* 安全側の打ち切り */
            budget--;
            device_tick();
        }
    }
    uint8_t stopf[64];
    uint32_t sl = seq_frame_build(stopf, sizeof(stopf), SEQ_TYPE_STOP,
                                  NULL, 0);
    pc_send_frame(stopf, sl);
    s_n_recs_got = collect_execlog(12.0, &term);
    CHECK(s_n_recs_got >= 3, "P2: partial records received (%u)",
          s_n_recs_got);
    CHECK(s_n_recs_got < gn2, "P2: partial (%u) < full (%u)",
          s_n_recs_got, gn2);
    CHECK(term == s_n_recs_got, "P2: terminator total %u == received %u",
          term, s_n_recs_got);
    printf("P2: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* ---- Phase 3: Phase 1 の再実行 ---- */
    printf("== P3 re-run of P1 scenario\n");
    before = s_failed;
    gn = build_golden(&cfg, s_golden, MAX_RECS);
    send_all_frames();
    s_n_recs_got = collect_execlog(12.0, &term);
    CHECK(term == s_n_recs_got, "P3: terminator total %u == received %u",
          term, s_n_recs_got);
    compare_with_golden(s_golden, gn, "P3");
    printf("P3: %s\n", (s_failed == before) ? "PASS" : "FAIL");

/* ---- Phase 4: STOP 直後の EXECLOG 整合性ストレス（P-2 回帰） ----
     * 実行が活発な時点で STOP を繰り返し送り、回収した EXECLOG の
     * 総数が、滞留が落ち着いた後のエンジン記録件数（最終状態）と
     * 毎回一致することを確認する。修正前の sim_app では、STOP の
     * 完了を待たずに送出すると step 実行中の追記を取りこぼす
     * 窓があった（決定的な再現は fw-ra8d-backend/test/
     * test_stop_race.c が担い、本フェーズは実経路のストレス
     * 回帰として置く） */
    printf("== P4 STOP race stress: emitted vs final engine count\n");
    before = s_failed;
    seqgen_cfg_t cfg4; seqgen_default_cfg(&cfg4);
    cfg4.n_targets = 250; cfg4.replies_per = 3; cfg4.words_per_msg = 7;
    cfg4.scan_us = 1000000; cfg4.seed = 20261115ull;
    uint32_t gn4 = build_golden(&cfg4, s_golden, MAX_RECS);
    int p4_bad = 0;
    for (int it = 0; it < 8; it++) {
        send_all_frames();
        {
            uint64_t budget = 10000;
            for (;;) {
                glue_status_t gs; glue_status(&gs);
                if (gs.sink_records >= 100) break;
                if (budget == 0) break;
                budget--;
                device_tick();
            }
        }
        uint8_t stopf[64];
        uint32_t sl = seq_frame_build(stopf, sizeof(stopf), SEQ_TYPE_STOP,
                                      NULL, 0);
        pc_send_frame(stopf, sl);
        s_n_recs_got = collect_execlog(12.0, &term);
        drive_ticks(500);   /* 滞留が落ち着くまで装置を進める */
        uint32_t final_n = engine_log_count(sim_app_engine());
        if (s_n_recs_got != final_n) p4_bad++;
        CHECK(term == s_n_recs_got, "P4[%d]: terminator %u == received %u",
              it, term, s_n_recs_got);
        CHECK(s_n_recs_got == final_n,
              "P4[%d]: emitted %u == final engine count %u",
              it, s_n_recs_got, final_n);
        CHECK(s_n_recs_got >= 3 && s_n_recs_got < gn4,
              "P4[%d]: partial %u < full %u", it, s_n_recs_got, gn4);
    }
    printf("P4: %s (mismatch iterations %d/8)\n",
           (s_failed == before) ? "PASS" : "FAIL", p4_bad);

    /* ---- Phase 5: 中断した転送の自律失効 (C-2) ----
     * BEGIN と DATA の一部だけ送って中断し、無受信のまま
     * 失効時間（試験ビルドでは 0.3 秒相当）を過ぎたら、
     * 再送が1回で通ることを確認する。失効が無い実装では、
     * 残った RECEIVING が再送の BEGIN をセッション閉鎖の
     * 引き金として消費し、記録が回収できない */
    printf("== P5 interrupted transfer expires; resend works first time\n");
    before = s_failed;
    seqgen_cfg_t cfg5; seqgen_default_cfg(&cfg5);
    cfg5.n_targets = 5; cfg5.replies_per = 2; cfg5.words_per_msg = 7;
    cfg5.scan_us = 300000; cfg5.seed = 20261116ull;
    uint32_t gn5 = build_golden(&cfg5, s_golden, MAX_RECS);
    for (uint32_t i = 0; i < 2 && i < s_n_frames; i++) {
        pc_send_frame(s_frames[i], s_frame_len[i]);
        advance_time(ENV_FRAME_GAP_COUNTS);
    }
    drive_ticks(1500);   /* 失効を待つ（装置時間で 1.5 秒） */
    send_all_frames();
    s_n_recs_got = collect_execlog(12.0, &term);
    CHECK(term == s_n_recs_got, "P5: terminator total %u == received %u",
          term, s_n_recs_got);
    CHECK(s_n_recs_got == gn5, "P5: full records %u == golden %u",
          s_n_recs_got, gn5);
    printf("P5: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    /* ---- Phase 6: 32bit 境界（旧モック時計の折り返し点）を
     * またぐ失効判定 ----
     * 旧ハーネスの 32bit モック時計が折り返した点（2^32）を
     * またいで中断した転送について、経過カウントで失効判定が
     * 正しく働くことを決定的に確認する。グルーの時計は 64bit
     * 化したため、折り返しそのものは再現しないが、境界を
     * またぐ経過測定が壊れていないことをここで固定する。
     * 時刻は時計を直接置いて作り、フレームは glue_rx_frame へ
     * 直接渡す。失効しきい値は試験ビルドで
     * 300000 µs × 120 = 36,000,000 カウント。
     * W1: 40,000,000 カウント経過 → 失効し、再送が1回で通る
     * W2: 20,000,000 カウント経過 → 失効せず、同じ転送が完結する */
    printf("== P6 staging expiry across the 2^32 counter boundary\n");
    before = s_failed;
    {
        const uint32_t base = 0xFF000000u;  /* 折り返しまで 16,777,216 */
        seqgen_cfg_t cfg6; seqgen_default_cfg(&cfg6);
        cfg6.n_targets = 5; cfg6.replies_per = 2; cfg6.words_per_msg = 7;
        cfg6.scan_us = 300000; cfg6.seed = 20261117ull;
        uint32_t gn6 = build_golden(&cfg6, s_golden, MAX_RECS);
        set_clock(base);
        glue_rx_frame(s_frames[0], s_frame_len[0]);
        glue_rx_frame(s_frames[1], s_frame_len[1]);
        set_clock((uint64_t) base + 40000000u);   /* 2^32 の境界をまたぐ */
        glue_poll();
        send_all_frames();
        s_n_recs_got = collect_execlog(12.0, &term);
        CHECK(term == s_n_recs_got,
              "P6-W1: terminator total %u == received %u",
              term, s_n_recs_got);
        CHECK(s_n_recs_got == gn6, "P6-W1: full records %u == golden %u",
              s_n_recs_got, gn6);

        cfg6.seed = 20261118ull;
        gn6 = build_golden(&cfg6, s_golden, MAX_RECS);
        set_clock(base);
        glue_rx_frame(s_frames[0], s_frame_len[0]);
        glue_rx_frame(s_frames[1], s_frame_len[1]);
        set_clock((uint64_t) base + 20000000u);   /* 境界をまたぐが失効未満 */
        glue_poll();
        for (uint32_t i = 2; i < s_n_frames; i++)
            glue_rx_frame(s_frames[i], s_frame_len[i]);
        s_n_recs_got = collect_execlog(12.0, &term);
        CHECK(term == s_n_recs_got,
              "P6-W2: terminator total %u == received %u",
              term, s_n_recs_got);
        CHECK(s_n_recs_got == gn6, "P6-W2: full records %u == golden %u",
              s_n_recs_got, gn6);
    }
    printf("P6: %s\n", (s_failed == before) ? "PASS" : "FAIL");

    printf("== Summary: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
