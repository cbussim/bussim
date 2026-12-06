/*
 * comm_test_ra8p.c -- 通信テスト（RA8P・MPU役）: スレッド構成と接続
 *
 * 目的：仕様フルセットのシミュレーターに先立つ最初の疎通確認。
 * バス⇔LAN の往復が通ることだけを見る。モード選択・ヘルスチェック・
 * パラメータ設定といった parameters.md の仕様は入れていない。
 *
 * 処理の流れ（ユーザー指定）：
 *   [バス→PC] IRQ0割込みでバスから7ワード取込 → UDP送信用に加工
 *             （マジック＋通しカウンタ）→ メッセージキュー（FromISR）
 *             → UDP送信タスクが読出 → サーバ（PC）へUDP送信
 *   [PC→バス] サーバからUDP受信 → 受信タスクが検証してキューへ
 *             → 次のIRQ0のタイミングでバスへ7ワード書出
 *   これを繰り返す。統計（割込み数・受信数・送信数・キュー溢れ数・
 *   エラー数）は comm_stats_t に保持し、デバッガから参照できる。
 *
 * パケット定義（シミュレータの骨格として追加）：
 *   このプログラムがシミュレータの骨格になるため、パケット定義は
 *   固定せず、PCからUDP（ポート50022、comm_test_core.h の形式）で
 *   渡せるようにした。受信タスクがデータ受信のついでに定義ポートも
 *   覗き、検証を通った定義を pending に置く。適用は IRQ0 側の生成
 *   （comm_pkt_build_next）の先頭＝メッセージ境界でのみ行うため、
 *   途中で定義が来ても、そのメッセージの途中では切り替わらない。
 *   書出キューが空の IRQ0 では、active な定義でテストメッセージを
 *   1件生成してバスへ書き出す（PCが流していない間も、定義どおりの
 *   ストリームがバスに出続ける）。定義が来なければ既定値で動く。
 *
 * ファイル構成：
 *   comm_test_core.c/.h … フレーム整形・統計型（ハード非依存）
 *   comm_board_ra8p.c/.h … FSP／バス／割込み開始／UDP の隔離層
 *   本ファイル           … FreeRTOSスレッド・キュー・IRQ0コールバック
 *
 * configuration.xml 側で必要な設定（未実施。サンプル ether_sample_ch0
 * を土台にすること）：
 *   - スレッド（シンボル名を本ファイルのエントリ関数名に一致させる）：
 *       comm_udp_tx_thread_entry … UDP送信タスク。優先度 4、
 *                                  スタック 2048 B（目安）
 *       comm_udp_rx_thread_entry … UDP受信タスク。優先度 4、
 *                                  スタック 2048 B（目安）
 *     ※ FreeRTOSの優先度は数が大きいほど高い（μITRON／VxWorksと逆）
 *   - キューは本ファイルの comm_test_init() で xQueueCreate により
 *     実行時生成する（コンフィギュレータでの生成は不要）。
 *     深さは両方向とも COMM_TEST_QUEUE_DEPTH（16）
 *   - パケット定義の受信に専用スレッドは追加しない。UDP受信タスクが
 *     ポート50022も兼務で覗く（ボード層のソケットは3本になる）
 *   - 外部割込み：IRQ0＝P400（CN2.11）→インスタンス名 g_sector_irq、
 *     Callback＝comm_test_irq0_callback。極性・検出条件は相手
 *     （RA8D側のセクタ通知波形）に合わせて設定すること
 *   - 外部バス：CS領域（SRAM・非同期）。TODO(P-14)
 *   - Ethernet ch0＋FreeRTOS+TCP。自局IPは .200→.201 へ変更（衝突回避）
 *   - hal_entry から comm_test_init() を1回呼ぶこと。
 *     IPリンクアップ時（サンプルのネットワークイベント経路）に
 *     comm_test_net_up() を呼ぶこと。
 *   - includeパスに親フォルダ（bus-mock-bench/）を追加し、
 *     busmock_params.h を見えるようにすること。
 *
 * 未確定点（仮置き。詳細は comm_board_ra8p.h の TODO 参照）：
 *   - TODO(P-14) バス読出／書出アドレス（CS0=0x80000000 仮置き）
 *   - TODO: サーバ（PC）のIP／ポート（192.168.1.100:50021 仮置き）
 *
 * 注意：この環境にはFSPが無いためビルド未確認。ハード非依存部
 * （comm_test_core.c）はホストgccで構文・往復テスト確認済み。
 * ボード層と本ファイルはスタブヘッダで構文確認のみ。
 */

#include <stdint.h>
#include <stdbool.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "hal_data.h"          /* external_irq_callback_args_t */

#include "comm_test_core.h"
#include "comm_board_ra8p.h"

/* ------------------------------------------------------------------ */
/* 状態                                                                */
/* ------------------------------------------------------------------ */

static QueueHandle_t g_to_udp_queue = NULL; /* 加工済みフレーム（バス→PC） */
static QueueHandle_t g_to_bus_queue = NULL; /* 書出待ち7ワード（PC→バス） */

static comm_stats_t g_stats;                /* 統計（デバッガ参照用） */
static uint32_t     g_frame_seq = 0u;       /* UDPフレームの通しカウンタ */
static volatile bool g_net_up = false;      /* UDP送受信の可否 */

static comm_pkt_gen_t g_pkt_gen;            /* パケット定義（pending/active）と生成状態 */

/* 統計の参照（ウォッチ／将来の報告用） */
const comm_stats_t * comm_test_stats(void)
{
    return &g_stats;
}

/* ------------------------------------------------------------------ */
/* IRQ0コールバック（セクタ割込み。configuration.xml の Callback 指定）*/
/*   1) バスから7ワード取込 → 加工 → キューへ（FromISR）               */
/*   2) 書出待ちがあれば1件取り出し、バスへ7ワード書出                 */
/* ------------------------------------------------------------------ */

void comm_test_irq0_callback(external_irq_callback_args_t * p_args)
{
    uint16_t       words[BUSMOCK_MSG_WORDS];
    comm_udp_frame_t frame;
    comm_bus_msg_t   out_msg;
    BaseType_t       woken = pdFALSE;

    (void) p_args;

    g_stats.irq_count++;

    /* --- バス→PC 方向 --- */
    comm_board_bus_read7(words);
    comm_udp_build(g_frame_seq++, words, &frame);
    if ((g_to_udp_queue != NULL) &&
        (xQueueSendFromISR(g_to_udp_queue, &frame, &woken) == pdTRUE))
    {
        g_stats.bus_rx_msgs++;
    }
    else
    {
        g_stats.rx_queue_overflows++;
    }

    /* --- PC→バス 方向（書出はIRQ0のタイミングで1件ずつ） --- */
    if ((g_to_bus_queue != NULL) &&
        (xQueueReceiveFromISR(g_to_bus_queue, &out_msg, &woken) == pdTRUE))
    {
        comm_board_bus_write7(out_msg.words);
        g_stats.bus_tx_msgs++;
    }
    else
    {
        /* 書出待ちが無ければ、active なパケット定義でテストメッセージを
         * 1件生成して書き出す。pending の適用（切替）は build_next の
         * 先頭＝このメッセージの生成開始時にだけ起きるため、生成の
         * 途中で定義が混ざることはない。 */
        (void) comm_pkt_build_next(&g_pkt_gen, out_msg.words);
        comm_board_bus_write7(out_msg.words);
        g_stats.bus_tx_msgs++;
        g_stats.pkt_gen_msgs++;
        g_stats.pkt_def_switches = g_pkt_gen.def_switches;
    }

    portYIELD_FROM_ISR(woken);
}

/* ------------------------------------------------------------------ */
/* UDP送信タスク：キューを読出 → サーバへUDP送信                       */
/* ------------------------------------------------------------------ */

void comm_udp_tx_thread_entry(void * pvParameters)
{
    comm_udp_frame_t frame;

    (void) pvParameters;

    for (;;)
    {
        if (xQueueReceive(g_to_udp_queue, &frame, portMAX_DELAY) != pdTRUE)
        {
            continue;
        }
        if (!g_net_up)
        {
            /* リンクアップ前は捨てる（詰まらせない） */
            g_stats.udp_tx_errors++;
            continue;
        }
        if (comm_board_udp_send(frame.bytes, COMM_TEST_UDP_FRAME_LEN))
        {
            g_stats.udp_tx_msgs++;
        }
        else
        {
            g_stats.udp_tx_errors++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* UDP受信タスク：サーバから受信 → 検証 → 書出キューへ                 */
/* ------------------------------------------------------------------ */

void comm_udp_rx_thread_entry(void * pvParameters)
{
    uint8_t        buf[64];
    uint8_t        defbuf[COMM_PKT_DEF_DGRAM_LEN];
    comm_bus_msg_t msg;
    int32_t        n;

    (void) pvParameters;

    for (;;)
    {
        if (!g_net_up)
        {
            vTaskDelay(pdMS_TO_TICKS(50u));
            continue;
        }

        /* --- データ（PC→バスの7ワード） --- */
        n = comm_board_udp_recv(buf, (uint32_t) sizeof buf);
        if (n > 0)
        {
            if (!comm_udp_parse(buf, (size_t) n, NULL, msg.words))
            {
                g_stats.udp_rx_errors++;
            }
            else if (xQueueSend(g_to_bus_queue, &msg, 0u) == pdTRUE)
            {
                g_stats.udp_rx_msgs++;
            }
            else
            {
                g_stats.tx_queue_drops++;
            }
        }

        /* --- パケット定義（ポート50022）もこのタスクで覗く ---
         * データ受信の1周（最大で受信タイムアウト100 ms）ごとに1回
         * 見るため、定義の反映は最大でもその程度遅れる。疎通テスト
         * および定義切替の確認には十分な速さとする。 */
        n = comm_board_pktdef_recv(defbuf, (uint32_t) sizeof defbuf);
        if (n > 0)
        {
            pkt_def_t def;

            if (comm_pkt_def_parse(defbuf, (size_t) n, &def))
            {
                bool ok;

                /* pending の書き換えが IRQ0 側（build_next の切替読み）と
                 * 競合しないようクリティカルセクションで守る。
                 * TODO: IRQ0の優先度が configMAX_SYSCALL_INTERRUPT_PRIORITY
                 * より高い構成ではこの保護は効かない。その場合は定義を
                 * キュー経由で渡す形に変えること（本実装で検討）。 */
                taskENTER_CRITICAL();
                ok = comm_pkt_def_offer(&g_pkt_gen, &def);
                taskEXIT_CRITICAL();

                if (ok)
                {
                    g_stats.pkt_def_accepted++;
                }
                else
                {
                    g_stats.pkt_def_rejected++;
                }
            }
            else
            {
                g_stats.pkt_def_rejected++;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* 初期化（hal_entry から1回）／リンクアップ通知                       */
/* ------------------------------------------------------------------ */

void comm_test_init(void)
{
    comm_stats_reset(&g_stats);
    comm_pkt_gen_init(&g_pkt_gen); /* active=既定値、pending なし */
    g_frame_seq = 0u;

    g_to_udp_queue = xQueueCreate(COMM_TEST_QUEUE_DEPTH,
                                  (UBaseType_t) sizeof(comm_udp_frame_t));
    g_to_bus_queue = xQueueCreate(COMM_TEST_QUEUE_DEPTH,
                                  (UBaseType_t) sizeof(comm_bus_msg_t));

    comm_board_init(); /* IRQ0の open／enable */
}

void comm_test_net_up(void)
{
    if (comm_board_udp_open())
    {
        g_net_up = true;
    }
}
