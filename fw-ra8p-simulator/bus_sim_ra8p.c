/*
 * bus_sim_ra8p.c -- AP-RA8P-0A シミュレーター（FPGA役）ファーム
 *
 * 役割（2026-12-04 役割反転）：RA8P が提示側、RA8D が受信側。
 *   T-01 バス提示：7語メッセージ（P-02）を外部バスへ繰り返し提示する。
 *        語の進行は受信側の RD サイクルに従う（RD 解除エッジで次語）。
 *        提示規律は board_sim_ra8p.h／fw-ra8d-backend と同じ。
 *   T-02 報告：提示件数を UDP で PC（192.168.1.100:50011）へ 1 秒周期で
 *        送る。受信側の [RX] 報告と対で、PC 側で送出件数と受信件数の
 *        照合ができるようにする（2026-12-01 の双方向照合の前提）。
 *
 * メッセージ形式（packet-definition.md 仮定義 v0.1、受信側 recv_core の
 * 照合規則に合わせる）：
 *   D0 = 種別＋通し番号（busmock_pack_d0。既定は案Aニブル形式）
 *   D1/D2 = 全種別共通の送信カウンタ（32ビット、メッセージごとに+1。
 *           受信側 rx_check_counter が連続性を見る）
 *   D3..D6 = 送信カウンタ +1..+4（下位16ビット。受信側のテンプレート
 *           照合 rx_check_template と同じ並びで、語の欠落・化けを
 *           どの照合モードでも検出できるようにする）
 *   種別はメッセージごとにリプライ（0xC）とスイープ（0x8）を交互に
 *   出す。通し番号は種別ごとに独立した12ビット（P-32）。
 *   ※ P-03 の本番比率はリプライ8通にスイープ1通。工程09-1の通信確認
 *     では両種別の経路を均等に通すため 1:1 とし、比率は
 *     SIM_SWEEP_PERIOD_MSGS で変更できるようにした。
 *
 * メッセージ間ギャップ：100 µs（SIM_GAP_US）。
 *   根拠：受信側（READY_MODE=0）は常時ポーリングで読み続けるため、
 *   ギャップ中も RD サイクルは回る。ギャップ中は種別 0 のアイドル語を
 *   駆動し、受信側の組立器が再同期で捨てる（recv_core.c）。100 µs は
 *   受信側の最大ウェイト読取周期（約 0.47 µs／語）の 200 倍以上で、
 *   受信側の読取スレッドが1メッセージ分の照合を終える余裕として置く。
 *   ギャップ中は RD エッジを数えない（アイドル語は提示件数に入らない）。
 *
 * スレッド構成は受信側プロジェクトの configuration.xml をそのまま使う：
 *   bus_reader_thread_entry … T-01（優先度 5）。関数名は生成コードの
 *                             エントリ名に合わせたもので、中身は提示側。
 *   hc_thread_entry         … 工程09-1では未使用（下記 TODO）。
 *   report_thread_entry     … T-02（優先度 3、1 秒周期）
 *   起動は受信側と同じ経路：src/hal_warmstart.c の R_BSP_WarmStart
 *   （POST_C）から bus_mock_simulator_init() を1回呼び、IPリンクアップ
 *   時に src/net_thread_entry.c から bus_mock_simulator_net_up() を呼ぶ。
 *
 * TODO（工程09-1の範囲外）：
 *   - ヘルスチェック応答：反転後の配線で RA8D 側が要求を出す線は
 *     RA8P の P101 に来る想定だが、本ビルドでは応答しない。
 *     P101 は競合防止のため pin_data.c から外し入力のままにしてある
 *     （RA8D 側が同線を駆動しても出力同士が衝突しないように）。
 *     応答が必要になったら P101 を入力割込みにして ANS（P100）へ
 *     返す経路を追加する（P-08/P-09）。
 *   - IRQ0 セクタ通知（P-05）：工程2で追加する。今は出さない。
 *   - FLAG／IRQ2 による提示開始（P-13/P-24）：READY_MODE=0 の
 *     ポーリング前提のため今は使わない。
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

#include "FreeRTOS.h"
#include "task.h"

#include "busmock_params.h"
#include "board_sim_ra8p.h"

/* ------------------------------------------------------------------ */
/* 調整値                                                              */
/* ------------------------------------------------------------------ */

#define SIM_GAP_US              (100u)  /* メッセージ間ギャップ（冒頭参照） */
#define SIM_SWEEP_PERIOD_MSGS   (2u)    /* 何通に1通をスイープにするか（2＝交互） */
#define SIM_RD_PHASE_TIMEOUT_MS (10u)   /* RD の各相（アサート／解除）待ち上限 */
#define SIM_REPORT_PERIOD_MS    (1000u) /* T-02 報告周期 */

/* ------------------------------------------------------------------ */
/* 状態                                                                */
/* ------------------------------------------------------------------ */

typedef struct
{
    uint64_t msgs;          /* 提示が完了したメッセージ総数 */
    uint64_t words;         /* RD 解除エッジで進んだ語数（アイドル語は除く） */
    uint32_t reply_tx;      /* リプライの完了件数 */
    uint32_t sweep_tx;      /* スイープの完了件数 */
    uint16_t reply_last_seq;
    uint16_t sweep_last_seq;
    uint32_t aborted;       /* RD タイムアウトで打ち切ったメッセージ数 */
    uint32_t stalls;        /* RD 待ちタイムアウトの回数 */
    uint32_t next_ctr;      /* 次メッセージの送信カウンタ値（D1/D2） */
} sim_stats_t;

static busmock_params_t g_params;
static sim_stats_t      g_st;
static uint16_t         g_seq_reply = 0u;   /* 種別ごとの通し番号（12ビット） */
static uint16_t         g_seq_sweep = 0u;
static volatile bool    g_net_up = false;
static uint16_t         g_last_msg[BUSMOCK_MSG_WORDS]; /* 直近の完了メッセージ（デバッグ用） */

/* ------------------------------------------------------------------ */
/* 初期化（R_BSP_WarmStart の POST_C から1回）                         */
/* ------------------------------------------------------------------ */

void bus_mock_simulator_init(void)
{
    busmock_params_init_defaults(&g_params);
    memset(&g_st, 0, sizeof g_st);
    sim_board_init();
}

/* ------------------------------------------------------------------ */
/* メッセージ生成                                                      */
/* ------------------------------------------------------------------ */

/* 通し番号と送信カウンタから7語を組み立てる。カウンタ類は進めない
 * （完了した時点で呼び手が進める。打ち切り時は同じ内容を再提示する）。 */
static void sim_build_message(uint8_t kind, uint16_t seq,
                              uint16_t msg[BUSMOCK_MSG_WORDS])
{
    busmock_kind_format_t fmt = (busmock_kind_format_t) g_params.kind_format;
    uint32_t ctr = g_st.next_ctr;
    uint32_t d1 = ctr & 0xFFFFu;

    if (fmt == BUSMOCK_KIND_FORMAT_BYTE)
    {
        /* 案B：D1 の上位ニブルは通し番号の下位と共有（recv_core.c の
         * カウンタ照合は D1 を 0x0FFF でマスクする前提に合わせる） */
        d1 = (ctr & 0x0FFFu) | ((uint32_t) (seq & 0x000Fu) << 12);
    }

    msg[0] = busmock_pack_d0(fmt, kind, seq);
    msg[1] = (uint16_t) d1;
    msg[2] = (uint16_t) (ctr >> 16);
    msg[3] = (uint16_t) (ctr + 1u);
    msg[4] = (uint16_t) (ctr + 2u);
    msg[5] = (uint16_t) (ctr + 3u);
    msg[6] = (uint16_t) (ctr + 4u);
}

/* ------------------------------------------------------------------ */
/* RD 従動                                                             */
/* ------------------------------------------------------------------ */

/* RD が want_asserted の状態になるまで待つ。タイムアウトで false。 */
static bool sim_wait_rd(bool want_asserted)
{
    uint32_t timeout = sim_us_to_cycles(SIM_RD_PHASE_TIMEOUT_MS * 1000u);
    uint32_t t0 = sim_cycle_now();

    while (sim_rd_asserted() != want_asserted)
    {
        if ((sim_cycle_now() - t0) >= timeout)
        {
            return false;
        }
    }
    return true;
}

/* RD の1サイクル（アサート→解除）を待つ。解除エッジで1語読まれた
 * ことになる（プリドライブ方式：語は既に駆動済み）。 */
static bool sim_wait_rd_cycle(void)
{
    if (!sim_wait_rd(true))
    {
        return false;
    }
    return sim_wait_rd(false);
}

static void sim_gap_wait(void)
{
    uint32_t cycles = sim_us_to_cycles(SIM_GAP_US);
    uint32_t t0 = sim_cycle_now();

    while ((sim_cycle_now() - t0) < cycles)
    {
    }
}

/* ------------------------------------------------------------------ */
/* T-01：バス提示スレッド                                              */
/* ------------------------------------------------------------------ */

void bus_reader_thread_entry(void * pvParameters)
{
    uint16_t msg[BUSMOCK_MSG_WORDS];
    uint32_t msg_index = 0u;

    (void) pvParameters;
    for (;;)
    {
        uint8_t  kind;
        uint16_t seq;
        bool     is_sweep = ((msg_index % SIM_SWEEP_PERIOD_MSGS) ==
                             (SIM_SWEEP_PERIOD_MSGS - 1u));
        bool     completed = true;
        uint32_t i;

        kind = is_sweep ? (uint8_t) BUSMOCK_KIND_SWEEP : (uint8_t) BUSMOCK_KIND_REPLY;
        seq  = is_sweep ? g_seq_sweep : g_seq_reply;
        sim_build_message(kind, seq, msg);

        /* 第0語の駆動は RD が解除されている間に行う（読取サイクルの
         * 途中でデータを変えない）。受信側が居なければタイムアウト
         * して待機し、報告スレッドは回し続ける。 */
        if (!sim_wait_rd(false))
        {
            g_st.stalls++;
            vTaskDelay(pdMS_TO_TICKS(1u));
            continue;
        }
        sim_drive_word(msg[0]);

        for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
        {
            if (!sim_wait_rd_cycle())
            {
                completed = false;
                break;
            }
            g_st.words++;
            if ((i + 1u) < BUSMOCK_MSG_WORDS)
            {
                sim_drive_word(msg[i + 1u]);
            }
        }

        if (completed)
        {
            g_st.msgs++;
            g_st.next_ctr++;
            if (is_sweep)
            {
                g_st.sweep_tx++;
                g_st.sweep_last_seq = seq;
                g_seq_sweep = (uint16_t) ((seq + 1u) & BUSMOCK_SEQ_MASK);
            }
            else
            {
                g_st.reply_tx++;
                g_st.reply_last_seq = seq;
                g_seq_reply = (uint16_t) ((seq + 1u) & BUSMOCK_SEQ_MASK);
            }
            memcpy(g_last_msg, msg, sizeof g_last_msg);
            msg_index++;
        }
        else
        {
            /* 途中で RD が止まった。カウンタ・通し番号は進めず、
             * アイドル語に戻して同じメッセージを最初から出し直す。
             * 受信側の組立器は次の D0 で再同期する。 */
            g_st.aborted++;
            g_st.stalls++;
            vTaskDelay(pdMS_TO_TICKS(1u));
        }

        sim_drive_word(SIM_IDLE_WORD);
        sim_gap_wait();
    }
}

/* ------------------------------------------------------------------ */
/* ヘルスチェックスレッド（工程09-1では未使用。冒頭 TODO 参照）       */
/* エントリ名は configuration.xml の生成スレッドに合わせる必要がある。*/
/* ------------------------------------------------------------------ */

void hc_thread_entry(void * pvParameters)
{
    (void) pvParameters;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(1000u));
    }
}

/* ------------------------------------------------------------------ */
/* T-02：報告スレッド（UDP）                                           */
/* ------------------------------------------------------------------ */

static int sim_appf(char * buf, size_t buf_len, int off, const char * fmt, ...)
{
    va_list ap;
    int n;
    if ((off < 0) || ((size_t) off >= buf_len))
    {
        return off;
    }
    va_start(ap, fmt);
    n = vsnprintf(&buf[off], buf_len - (size_t) off, fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        return off;
    }
    if ((size_t) n >= buf_len - (size_t) off)
    {
        return (int) buf_len - 1;
    }
    return off + n;
}

void bus_mock_simulator_report_now(void)
{
    char buf[512];
    int off = 0;

    off = sim_appf(buf, sizeof buf, off,
                   "[TX] msgs=%llu words=%llu abort=%lu stalls=%lu\r\n",
                   (unsigned long long) g_st.msgs,
                   (unsigned long long) g_st.words,
                   (unsigned long) g_st.aborted,
                   (unsigned long) g_st.stalls);
    off = sim_appf(buf, sizeof buf, off,
                   "[TX] reply tx=%lu last_seq=%u | sweep tx=%lu last_seq=%u"
                   " | next_ctr=%lu gap_us=%lu\r\n",
                   (unsigned long) g_st.reply_tx,
                   (unsigned) g_st.reply_last_seq,
                   (unsigned long) g_st.sweep_tx,
                   (unsigned) g_st.sweep_last_seq,
                   (unsigned long) g_st.next_ctr,
                   (unsigned long) SIM_GAP_US);
    if ((off > 0) && g_net_up)
    {
        (void) sim_udp_send(buf, (uint32_t) off);
    }
}

void report_thread_entry(void * pvParameters)
{
    (void) pvParameters;
    while (!g_net_up)
    {
        vTaskDelay(pdMS_TO_TICKS(50u));
    }
    for (;;)
    {
        bus_mock_simulator_report_now();
        vTaskDelay(pdMS_TO_TICKS(SIM_REPORT_PERIOD_MS));
    }
}

/* IPリンクアップ時にサンプル側（netスレッド）から呼ばれるフック。 */
void bus_mock_simulator_net_up(void)
{
    if (sim_udp_open())
    {
        g_net_up = true;
    }
}
