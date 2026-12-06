/*
 * bus_master_ra8p.c -- AP-RA8P-0A 対抗側（本番MPU＝既設RA8Dの代役）ファーム
 *
 * 役割（design.md §4.3）：
 *   R-01 バス読取・照合：外部バスコントローラ（マスタ）でシミュレーター
 *        （FPGA役）の読出口を読み、7語メッセージとして組み立て、
 *        packet-definition.md に従って照合する。本番MPUの読み方に寄せ、
 *        読み取りペース（バスウェイト＋ソフトウェイト）は調整可能にする。
 *   R-02 ヘルスチェック発行：周期（既定500 ms、P-08）でシミュレーターへ
 *        要求を出し、応答遅延をサイクル計測する。最大遅延と100 µs期限
 *        （P-09）超過数を保持する。フラッド中の応答遅延プローブを兼ねる
 *        （本番STCの100 µs応答構造の模擬）。
 *   R-03 セクタ通知受信：IRQ0（1周64回）を受けて数える。
 *   R-04 報告：集計をUDPでPCへ周期送信する（netスレッド連携）。
 *
 * ファイル構成：
 *   recv_core.c/.h … 組立・照合・集計（ハード非依存、gcc確認済み）
 *   board_ra8p.c/.h … FSP／バス／割込み／GPIO／UDP／DWT の隔離層
 *   本ファイル     … FreeRTOSスレッド構成と両者の接続
 *
 * 照合規則について：旧雛形の固定パターン照合（[0]通し番号、[3]seq^0x5A00、
 * [4]seq*7+0x1234、[5]0xA500|sector、[6]XOR）は protocol.md v0.3 で
 * 廃止され、packet-definition.md（種別＋12ビット通し番号）に置き換えた。
 *
 * configuration.xml 側で必要な設定（未実施。サンプル ether_sample_ch0
 * を土台にすること）：
 *   - スレッド（シンボル名を本ファイルのエントリ関数名に一致させる）：
 *       bus_reader_thread_entry … R-01。優先度 5、スタック 2048 B（目安）。
 *                                 データ待ちは board_wait_data_ready の
 *                                 ブロッキング待ち（READY_MODE 2 はタスク
 *                                 通知、1 は 1 tick ディレイ、0 は即時）。
 *                                 完成メッセージはキューへ渡すだけ
 *       hc_thread_entry         … R-02。優先度 6（計測の検出遅延を抑える
 *                                 ため読取より上。応答待ちのスピンは最大でも
 *                                 期限×10＝1 msに制限）、スタック 2048 B
 *       report_thread_entry     … R-04＋照合の消費者。優先度 3、スタック
 *                                 4096 B（整形用）。キューの受信でブロックし、
 *                                 照合・キャプチャと1秒周期の報告を行う
 *     ※ FreeRTOSの優先度は数が大きいほど高い（μITRON／VxWorksと逆）
 *   - 外部割込み：IRQ0＝P400（CN2.11）→ g_sector_irq／sector_irq_callback、
 *     IRQ2＝P100（CN3.24）→ g_reply_irq／reply_irq_callback
 *   - 外部バス：CS領域（SRAM・非同期）とバスウェイト。P-14 確定（CS0=0x60000000）
 *   - Ethernet ch0＋FreeRTOS+TCP。自局IPは .200→.201 へ変更（衝突回避）
 *   - bus_mock_receiver_init() は、RTOS 構成では hal_entry() が呼ばれない
 *     （生成 main.c／BSP 起動コードに呼出し元が無いことを確認済み）ため、
 *     プロジェクト側 src/hal_warmstart.c の R_BSP_WarmStart
 *     （BSP_WARM_START_POST_C）から1回呼ぶこと。POST_C は main() より前で、
 *     ピン設定（R_IOPORT_Open）と SDRAM 初期化の後に位置し、初回バス
 *     アクセスより前に初期化が完了する。
 *     IPリンクアップ時（サンプルのネットワークイベント経路）に
 *     bus_mock_receiver_net_up() を呼ぶこと。
 *
 * 未確定点（ファイル冒頭に集約。詳細は各ファイルの TODO 参照）：
 *   - TODO(P-13) FLAGの位置（アドレス／ビット）。現状 READY_MODE=0
 *     （常時ポーリング）で動作し、FLAG参照は board_ra8p.c に仮置き済み
 *   - P-14 確定（2026-11-28）：読取アドレスとCS領域の対応（CS0=0x60000000、語0）
 *   - TODO(P-15) 機数換算係数 m は受信側では使わない（測定後の換算はPC側）
 *   - TODO(P-20) ヘルスチェック線のピン割付・極性（プレースホルダあり）
 *   - TODO: D2内の送信モードビット配分（recv_core.c のカウンタ照合参照）
 *   - TODO: PCアプリ側の報告受信ポート（BUSMOCK_RX_REPORT_PORT）との整合
 *
 * 注意：この環境にはFSPが無いためビルド未確認。ハード非依存部
 * （recv_core.c）はホストgccで構文・動作確認済み。
 */

#include <stdint.h>
#include <stdbool.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "busmock_params.h"
#include "recv_core.h"
#include "board_ra8p.h"

/* ------------------------------------------------------------------ */
/* 状態                                                                */
/* ------------------------------------------------------------------ */

static busmock_params_t g_params;                 /* 共有パラメータの保持写し */
static rx_core_t        g_core;                   /* 検証コア */
static volatile bool    g_rx_enabled = true;      /* 読取の実行可否 */
static volatile bool    g_net_up     = false;     /* UDP報告の可否 */
static volatile uint32_t g_words_read = 0u;       /* バスから読んだ総語数 */

/* 完成メッセージの引き渡し（読取スレッド → 消費者＝報告スレッド）。
 * 読取は組立まで、照合とキャプチャは消費者が行う。深さは実装上の
 * 上限であり仕様値ではない。満杯時は捨てて g_msg_drops に数える。 */
#define BUSMOCK_MSG_QUEUE_DEPTH  (8u)
static QueueHandle_t s_msg_queue = NULL;
static volatile uint32_t g_msg_drops = 0u;        /* キュー満杯で捨てた件数 */

uint32_t bus_mock_receiver_msg_drops(void)
{
    return g_msg_drops;
}

/* ------------------------------------------------------------------ */
/* 初期化（R_BSP_WarmStart の POST_C から1回。呼出し経路は冒頭参照）  */
/* ------------------------------------------------------------------ */

void bus_mock_receiver_init(void)
{
    busmock_params_init_defaults(&g_params);
    rx_core_init(&g_core, &g_params, RX_VFLAG_COUNTER_CHECK);
    if (s_msg_queue == NULL)
    {
        s_msg_queue = xQueueCreate(BUSMOCK_MSG_QUEUE_DEPTH,
                                   sizeof(uint16_t[BUSMOCK_MSG_WORDS]));
    }
    board_init();
    board_set_read_addr(g_params.read_addr); /* P-14 確定：語0（オフセット 0x0000） */
}

/* パラメータ写しの差し替え（将来のPC経路／デバッガからの変更用）。 */
void bus_mock_receiver_apply_params(const busmock_params_t * params)
{
    g_params = *params;
    rx_core_set_params(&g_core, &g_params);
    board_set_read_addr(g_params.read_addr);
}

const busmock_params_t * bus_mock_receiver_params(void)
{
    return &g_params;
}

/* 読取の開始／停止（将来の制御経路用。当面は常時有効）。 */
void bus_mock_receiver_set_enabled(bool enabled)
{
    g_rx_enabled = enabled;
}

/* 読み取りペース（ソフトウェイト、サイクル数。0＝最速）。
 * 本命はFSP側バスウェイト設定。こちらは粗い上乗せ調整用。 */
void bus_mock_receiver_set_pace_cycles(uint32_t cycles)
{
    board_set_pace_cycles(cycles);
}

/* ------------------------------------------------------------------ */
/* R-01：バス読取・照合スレッド                                        */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* 対向機プロファイル（可変応答の試験条件）                            */
/* ------------------------------------------------------------------ */

static rx_peer_profile_t g_peer = { 0u, 0u };

void bus_peer_profile_set(const rx_peer_profile_t * p)
{
    if (p != NULL)
    {
        g_peer = *p;
    }
}

const rx_peer_profile_t * bus_peer_profile_get(void)
{
    return &g_peer;
}

/* 指定サイクル数だけビジーウェイトする（対向機の遅さの注入用。
 * 読取スレッドが回らなくなること自体が試験条件なので、ここでは
 * タスクをブロックしない）。 */
static void peer_spin_cycles(uint32_t cycles)
{
    uint32_t until = board_cycle_now() + cycles;
    while ((int32_t) (board_cycle_now() - until) < 0)
    {
    }
}

void bus_reader_thread_entry(void * pvParameters)
{
    uint16_t msg[BUSMOCK_MSG_WORDS];
    bool msg_start_pending = true;   /* 次の読みは「通の先頭」 */

    (void) pvParameters;
    board_set_reader_task(xTaskGetCurrentTaskHandle()); /* MODE 2 の通知先 */
    for (;;)
    {
        uint16_t w;

        if (!g_rx_enabled)
        {
            vTaskDelay(pdMS_TO_TICKS(10u));
            continue;
        }
        /* データ待ちはブロッキング（board_wait_data_ready、待ち方は
         * READY_MODE 側）。タイムアウトは有効フラグ再確認のための
         * 通常起床であり、フラグを見て回ることはしない。 */
        if (!board_wait_data_ready(100u))
        {
            continue;
        }

        if (msg_start_pending && (g_peer.read_start_delay_us > 0u))
        {
            /* FLAG を見てから読み始めるまでの遅延を注入する */
            peer_spin_cycles(board_us_to_cycles(g_peer.read_start_delay_us));
        }
        msg_start_pending = false;

        w = board_bus_read_word();
        g_words_read++;

        if (rx_asm_feed_word(&g_core, w, msg))
        {
            msg_start_pending = true;
            /* 1件そろった。読了としてFLAGを落とす（P-24）。
             * TODO(P-13): 実クリア手順はFLAG位置の確定後に board 側で実装。 */
            board_data_clear();
            /* 照合とキャプチャは消費者（報告スレッド）へキューで渡す。
             * 読取ループの中で照合・送信はしない。
             * g_core.st の書込み分担：resync_drops は本スレッド、
             * 照合系は消費者、hc 系は HC スレッド（各々単独書込み）。 */
            if (xQueueSend(s_msg_queue, msg, 0u) != pdPASS)
            {
                g_msg_drops++;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* R-02：ヘルスチェック発行スレッド                                    */
/* ------------------------------------------------------------------ */

static void hc_do_once(void)
{
    /* タイムアウトは期限（100 µs）の10倍＝1 ms。スピン上限をここで縛る。 */
    uint32_t timeout_cycles = board_us_to_cycles(BUSMOCK_HC_DEADLINE_US * 10u);
    uint32_t elapsed_cycles = 0u;
    bool ok = board_hc_transact(timeout_cycles, &elapsed_cycles);
    uint32_t latency_us = ok ? board_cycles_to_us(elapsed_cycles) : 0u;

    rx_hc_record(&g_core, ok, latency_us, BUSMOCK_HC_DEADLINE_US);
}

void hc_thread_entry(void * pvParameters)
{
    TickType_t last_wake = xTaskGetTickCount();

    (void) pvParameters;
    for (;;)
    {
        uint32_t period_ms = g_params.hc_period_ms; /* P-08：毎回読み直す */
        if (period_ms < 10u)
        {
            period_ms = 10u;
        }
        if (period_ms > 60000u)
        {
            period_ms = 60000u;
        }
        if (g_peer.hc_jitter_ms > 0u)
        {
            /* 決定的LCGで ±jitter_ms のジッタを付ける（再現性のため） */
            static uint32_t lcg = 0x2A8D1234u;
            lcg = lcg * 1664525u + 1013904223u;
            int32_t off = (int32_t) ((lcg >> 8) % (2u * g_peer.hc_jitter_ms + 1u))
                          - (int32_t) g_peer.hc_jitter_ms;
            int32_t p = (int32_t) period_ms + off;
            period_ms = (p < 10) ? 10u : (uint32_t) p;
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(period_ms));
        hc_do_once();
    }
}

/* ------------------------------------------------------------------ */
/* R-04：報告スレッド（UDP）                                           */
/* ------------------------------------------------------------------ */

void bus_mock_receiver_report_now(void)
{
    rx_stats_t st;
    char buf[768];
    int n;

    rx_stats_snapshot(&g_core, &st);
    st.words_read      = g_words_read;
    st.sector_count    = board_sector_count();
    st.reply_irq_count = board_reply_irq_count();

    n = rx_format_report(&st, buf, sizeof buf);
    if ((n > 0) && g_net_up)
    {
        (void) board_udp_send(buf, (uint32_t) n);
    }
}

void report_thread_entry(void * pvParameters)
{
    /* 消費者：完成メッセージのキューでブロックし、着信したら照合と
     * キャプチャを行う。報告は1秒周期で、キューのタイムアウトが
     * その起床を兼ねる（送信は本スレッドだけが行う）。
     * リンクアップ前でも照合は進める。報告だけを待たせる。 */
    TickType_t last_report = xTaskGetTickCount();

    (void) pvParameters;
    for (;;)
    {
        uint16_t msg[BUSMOCK_MSG_WORDS];
        TickType_t elapsed = xTaskGetTickCount() - last_report;
        TickType_t wait = (elapsed >= pdMS_TO_TICKS(1000u))
                          ? 0u : (pdMS_TO_TICKS(1000u) - elapsed);

        if (xQueueReceive(s_msg_queue, msg, wait) == pdPASS)
        {
            board_capture_push(msg);
            rx_verify_message(&g_core, msg);
        }

        if ((xTaskGetTickCount() - last_report) >= pdMS_TO_TICKS(1000u))
        {
            if (g_net_up)
            {
                bus_mock_receiver_report_now();
            }
            last_report = xTaskGetTickCount();
        }
    }
}

/* IPリンクアップ時にサンプル側（netスレッド／ネットワークイベント）から
 * 呼ばれるフック。報告用ソケットを開く。 */
void bus_mock_receiver_net_up(void)
{
    if (board_udp_open())
    {
        g_net_up = true;
    }
}
