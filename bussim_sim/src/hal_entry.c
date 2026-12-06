/*
 * hal_entry.c -- 模擬装置の起動スレッドとブート状態
 *
 * 役割：起動ステージを順に進める。FSP の共通初期化は生成コード
 * net_thread_func が net_thread_entry の前に完了しているため、
 * 本ファイルから rtos_startup_common_init() を呼んではならない
 * （二重呼び出しの不具合と修正経緯は hal_entry() 先頭の注記）。
 *   1 領域登録 → 2 sim_app_init（エンジンとバックエンド生成）
 *   → 3 ネットワーク初期化（net_init、FreeRTOS+TCP）
 *   → 4 UDP シム起動（ra8d_udp_shim_start。受信タスク生成
 *     だけでなく、ソケット生成・bind 完了＝LISTENING 到達
 *     まで有界待ちし、失敗・時間切れは負値で戻る）
 * いずれの段階でも失敗したら値を残して明示停止し、通常動作へ
 * 進まない（P-3 の規律）。ステージ 5 到達は UDP ポートが
 * 待ち受け状態にあることを含む。全段階が済んだら自スレッド
 * を終了する。
 * 以後の表の登録は受信タスク経由でグルーが sim_app_load_table
 * で行う。
 *
 * ブート状態：領域 0（32,768 語、デバイス語上限＝計画 A）だけを
 * 登録し、イベント列は END のみのプレースホルダにする。実データ
 * は何も提示されない。
 */
#include "bsp_api.h"
#include "FreeRTOS.h"
#include "task.h"

#include "sim_app.h"
#include "backend_ra8d.h"
#include "engine.h"
#include "net_init.h"

/* UDP 媒体シムの起動と起動状態
 * （fw-transfer/ra8d_app/ra8d_udp_shim.c、公開 API は
 *  ra8d_udp_shim.h。失敗の内訳は ra8d_udp_shim_status() で
 *  識別できる） */
#include "ra8d_udp_shim.h"

/* PHY 診断（段階4失敗時）に使う FSP の PHY 読み取り API と
 * PHY 制御ブロック。読み取り専用で、書き込みは行わない */
#include "common_data.h"
#include "r_ether_phy.h"

/* ETHERC0／EDMAC／PFS のレジスタ定義（backend_ra8d.c と同じ
 * プロジェクト内シム経由） */
#include "iodefine.h"

/* 自律提示スイッチ（2026-12-05、工程09-1 バス開通確認用）。
 * 1 のとき、起動後に内蔵の固定シーケンスを UDP シムと同じ
 * グルー経路（glue_rx_frame）へ投入し、PC・LAN なしでバス提示
 * を開始する。0 のときは従来動作（本ファイルの他部分は不変）。
 * 切り替えはこの定義の書き換えで行う */
#ifndef BUSSIM_AUTO_SEQ
#define BUSSIM_AUTO_SEQ 1
#endif

/* レシーバ・スタブスイッチ（2026-12-05、工程09-1 の間の対応）。
 * 1 のとき、RA8P 受信機の検証コア（recv_core）を RA8D 内の
 * 別スレッド（rx_stub）で動かし、バス I/O 経由で提示を取り
 * 込む。RA8D 側は実機そのもので、受信側だけを代行する形。
 * 実対抗が RD を駆動する構成では必ず 0 にすること。
 * 切り替えはこの定義の書き換えで行う */
#ifndef BUSSIM_RX_STUB
#define BUSSIM_RX_STUB 0
#endif

#if BUSSIM_RX_STUB
#include "rx_stub.h"
#endif

#if BUSSIM_AUTO_SEQ
#include "../fw-transfer/seqwire.h"
#include "../fw-transfer/seq_codec.h"
#include "../fw-transfer/ra8d_app/ra8d_ether_glue.h"
#endif

/* rtos_startup_common_init() は宣言も含め本ファイルでは使わない。
 * 生成コード側で完了済みの共通初期化を再度呼ぶと、消費済みの
 * 共通初期化セマフォで永久に待つ（hal_entry() 先頭の注記）。 */

/* エンジン用ストレージ（静的確保。計画 A の静的見積りに含む）。
 * サイズは実所要 sizeof(engine_t) と一致する ENGINE_STORAGE_SIZE
 * （engine.h。旧値は概数 340 KiB で 18,216 B の過大確保だった。
 * 2026-11-15 r10 で適正化） */
static uint8_t  s_engine_storage[ENGINE_STORAGE_SIZE] __attribute__((aligned(8)));
/* 領域 0 のデータ実体（32,768 語） */
static uint16_t s_region0_words[32768U] __attribute__((aligned(4)));

static const ev_t s_boot_events[] =
{
    { .ev_id = 1, .time_kind = TK_NONE, .time = 0, .action = EV_END },
};
static const seq_desc_t s_boot_seqs[] =
{
    { .seq_id = 1, .arb_prio = 0, .events = s_boot_events, .n_events = 1 },
};
static const region_desc_t s_boot_regions[] =
{
    { .id = 0, .capacity_words = 32768U, .loaded_words = 0U, .generation = 1U, .owner_seq = -1 },
};

/* 初期化結果（監査 P-3 の修正）：失敗時は値を残したまま
 * 明示的に停止し、通常動作へ進まない。デバッガから読める */
static volatile int s_boot_result;

/* 起動ステージ（正式 FSP 統合、2026-11-15）：どの段階まで
 * 進んだかを識別するための状態。失敗時は s_boot_result に
 * その段階の戻り値（または段階固有の負値）が残る
 *   0 = ピン設定の適用（R_IOPORT_Open）
 *   1 = 領域登録、2 = sim_app_init（内部でバックエンドの
 *       FSP 初期化を含む。内訳は backend_ra8d_init_error()）
 *   3 = ネットワーク初期化（net_init。内訳は net_init_status()）
 *   4 = UDP シム起動（内訳は ra8d_udp_shim_status()）
 *   5 = 全段階完了（UDP 待ち受け状態を含む）                 */
static volatile int s_boot_stage;

/* ピン設定の適用失敗（R_IOPORT_Open の戻り値と区別する） */
#define BOOT_ERR_IOPORT_OPEN (-9)
/* ネットワーク初期化の失敗（net_init の戻り値と区別する） */
#define BOOT_ERR_NET_INIT    (-10)
/* UDP シムの起動失敗（受信タスク生成失敗・ソケット生成／
 * bind 失敗・有界待ち時間切れのいずれか。内訳は下記
 * s_boot_shim_status と ra8d_udp_shim_status() で識別） */
#define BOOT_ERR_SHIM_START  (-11)

/* ステージ 4 失敗時に確定したシム側の起動状態の写し
 * （状態・失敗箇所・+TCP 戻り値・待ち経過。デバッガから
 * 読める。成功時は NOT_STARTED のまま） */
static volatile ra8d_udp_shim_status_t s_boot_shim_status;

/* 段階4失敗時の PHY 診断（2026-11-23 追加）。リンク不成立の原因
 * 切り分けのため、失敗ループに入る前に PHY レジスタを直接読み、
 * 戻り値と値を保持する。停止中にデバッガからメモリ読み取りだけで
 * 取得できる（GDB の関数呼び出しは本デバッグ環境では使えない
 * ため、取得はファームウェア側で行う）。読み取り専用。
 * 対象と順序：2, 3, 0, 1（1回目）, 1（2回目）, 4, 5, 31, 2（再読）。
 * BMSR（レジスタ 1）のリンクビットは Latch Low のため 2 回読み、
 * 判定は 2 回目で行う。識別の再読は読み取りの整合確認 */
#define PHY_DIAG_N           (9U)
static const uint32_t    s_phy_diag_regs[PHY_DIAG_N] __attribute__((unused)) =
{ 2U, 3U, 0U, 1U, 1U, 4U, 5U, 31U, 2U };
static volatile int32_t  s_phy_diag_err[PHY_DIAG_N];
static volatile uint32_t s_phy_diag_val[PHY_DIAG_N];
static volatile uint32_t s_phy_diag_done;

/* 段階4失敗時の追加の写し（同じ取得でまとめて取る保険分）。
 * MDIO が応答しない場合の切り分けに必要な MCU 側の状態であり、
 * これらも読み取り専用で取得する。
 * ETHERC0 の写し（順序：ECMR, ECSR, ECSIPR, PIR, PSR。PIR は
 * MDIO／MDC の現在の線レベル、PSR の LMON は ET0_LINKSTA 入力）
 * EDMAC の写し（順序：EESR, EDTRR, EDRRR）
 * ピン機能設定の写し（順序：P401 = ET0_MDC、P402 = ET0_MDIO、
 * P403 = ET0_LINKSTA の PmnPFS。ピン対応は AP-RA8D-0A 回路図
 * CD 第1.4版と RA8D1 データシートの端子機能表による） */
static volatile uint32_t s_phy_diag_etherc[5];
static volatile uint32_t s_phy_diag_edmac[3];
static volatile uint32_t s_phy_diag_pfs[3];

/* PHY アドレス走査：アドレス 0〜31 の識別レジスタ 2 の値と
 * 戻り値。応答するアドレスでは 0x0007 が読めるはずであり、
 * 無応答のアドレスでは MDIO が引き上げられたままの値になる。
 * 設定アドレス（s_phy_diag_cfg_addr）以外で応答があれば、
 * ストラップと設定の不一致と分かる */
static volatile int32_t  s_phy_scan_err[32];
static volatile uint32_t s_phy_scan_val[32];
static volatile uint32_t s_phy_diag_cfg_addr;

#if BUSSIM_AUTO_SEQ
/* ---- 自律提示（工程09-1 バス開通確認用） ----
 * LAN 未接続（使用者の判断）のため、PC → UDP → グルーの通常
 * 経路では提示を開始できない。本ブロックは、起動後に固定の
 * 内蔵シーケンスを、UDP シムが受信時に使うのと同一の経路
 * （glue_init → glue_rx_frame ×5 → glue_poll 周期）で投入し、
 * エンジンにバス提示を開始させる。媒体だけが存在しない形で、
 * グルー・アプリ核・エンジン・バックエンドは実物を使う。
 *
 * シーケンス内容は工程6最小シナリオ stage6-min
 * （docs/design/examples/stage6_min_gen.c）の構成を複数通へ
 * 拡張したもの：シーケンス1本（seq_id=1、arb=0）、領域1個
 * （id=0、世代1）、通ごとに PRESENT（TK_ABS）→ IRQ_SET
 * （TK_NONE、aux=線0を立てる=256）の対、最後に END。
 * 語列は stage6-min と同じ形（第0語 D0[15:12]=種別、
 * D0[11:0]=種別ごとの通し番号（1始まり）、残りは
 * 0x1111×語位置）。種別は parameters.md P-31 の
 * 応答 0xC／スイープ 0x8 を交互に置く。通の間隔は
 * seqgen の既定 spacing_us=60 µs（fw-transfer/seqgen.c の
 * seqgen_default_cfg）。フレーム組立は stage6_min_gen.c と
 * 同じく seq_codec の実コードで行う（BEGIN/DATA/RDATA/
 * END/START の5フレーム）。
 * 投入先 peer トークンは、UDP 受信が無いためシムの
 * glue_last_peer_token() が返す 0 で全フレーム一貫する。
 * EXECLOG の送出は送信先未設定のため媒体層で失敗し、
 * グルー側は送出を打ち切ってセッションを閉じる（提示自体
 * には影響しない）。 */
#define AUTO_SEQ_N_MSGS    4u
#define AUTO_SEQ_N_EVENTS  (AUTO_SEQ_N_MSGS * 2u + 1u)   /* 9 */
#define AUTO_SEQ_N_WORDS   (AUTO_SEQ_N_MSGS * 7u)        /* 28 */
#define AUTO_SEQ_SPACING_US 60u   /* seqgen_default_cfg の spacing_us */

static const ev_t s_auto_events[AUTO_SEQ_N_EVENTS] =
{
    { .ev_id = 1, .time_kind = TK_ABS,  .action = EV_PRESENT,
      .prov = PROV_CONFIG, .time = 0, .region = 0, .offset = 0,
      .length = 7, .generation = 1, .src_ref = 1 },
    { .ev_id = 2, .time_kind = TK_NONE, .action = EV_IRQ_SET,
      .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 2 },
    { .ev_id = 3, .time_kind = TK_ABS,  .action = EV_PRESENT,
      .prov = PROV_CONFIG, .time = AUTO_SEQ_SPACING_US, .region = 0,
      .offset = 7, .length = 7, .generation = 1, .src_ref = 3 },
    { .ev_id = 4, .time_kind = TK_NONE, .action = EV_IRQ_SET,
      .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 4 },
    { .ev_id = 5, .time_kind = TK_ABS,  .action = EV_PRESENT,
      .prov = PROV_CONFIG, .time = AUTO_SEQ_SPACING_US * 2u,
      .region = 0, .offset = 14, .length = 7, .generation = 1,
      .src_ref = 5 },
    { .ev_id = 6, .time_kind = TK_NONE, .action = EV_IRQ_SET,
      .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 6 },
    { .ev_id = 7, .time_kind = TK_ABS,  .action = EV_PRESENT,
      .prov = PROV_CONFIG, .time = AUTO_SEQ_SPACING_US * 3u,
      .region = 0, .offset = 21, .length = 7, .generation = 1,
      .src_ref = 7 },
    { .ev_id = 8, .time_kind = TK_NONE, .action = EV_IRQ_SET,
      .prov = PROV_CONFIG, .aux = 0u | (1u << 8), .src_ref = 8 },
    { .ev_id = 9, .time_kind = TK_NONE, .action = EV_END,
      .prov = PROV_CONFIG, .src_ref = 9 },
};

/* 語列：応答（0xC）・スイープ（0x8）を交互に各2通。
 * 通し番号は種別ごとに 1 から（stage6-min の 0xC001 と同じ） */
static const uint16_t s_auto_words[AUTO_SEQ_N_WORDS] =
{
    0xC001, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
    0x8001, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
    0xC002, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
    0x8002, 0x1111, 0x2222, 0x3333, 0x4444, 0x5555, 0x6666,
};

/* 自律提示の状態（P-3 の規律：デバッガから読み出せる静的状態）
 *   0 = 未開始、1 = 5フレーム投入済み（START 受理は glue 側の
 *   状態で別途識別できる） */
static volatile int      s_auto_seq_state;
static volatile uint32_t s_auto_table_crc;
static volatile uint32_t s_auto_data_crc;

static void auto_seq_feed_table(void)
{
    /* フレーム組立バッファは CPU だけが使うため DTCM に置く
     * （UDP シムの受信バッファ、EXECLOG 組立バッファと同じ置き方。
     * SRAM 側は NS バッファ開始アドレス 0x220E0000 が固定のため、
     * ここに置くとリンクで領域を超過する） */
    static uint8_t frame[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD]
        __attribute__((section(".dtcm_bss")));
    static uint8_t payload[SEQ_MAX_PAYLOAD]
        __attribute__((section(".dtcm_bss")));
    static uint8_t recs[AUTO_SEQ_N_EVENTS * SEQ_REC_SIZE];
    static uint8_t word_bytes[AUTO_SEQ_N_WORDS * 2u];
    uint32_t plen, fl;

    for (uint32_t i = 0; i < AUTO_SEQ_N_EVENTS; i++)
        seq_rec_pack(&s_auto_events[i], 1, recs + i * SEQ_REC_SIZE);
    for (uint32_t i = 0; i < AUTO_SEQ_N_WORDS; i++)
        seq_put_u16(word_bytes + i * 2u, s_auto_words[i]);
    uint32_t tcrc = seq_crc32(recs, sizeof(recs));
    uint32_t dcrc = seq_crc32(word_bytes, sizeof(word_bytes));
    s_auto_table_crc = tcrc;
    s_auto_data_crc  = dcrc;

    /* SEQ_BEGIN（stage6_min_gen.c と同じ組立） */
    seq_begin_t b;
    memset(&b, 0, sizeof(b));
    b.total_events = AUTO_SEQ_N_EVENTS;
    b.total_words  = AUTO_SEQ_N_WORDS;
    b.table_crc32  = tcrc;
    b.data_crc32   = dcrc;
    b.n_seqs = 1; b.n_regions = 1;
    b.descs[0].seq_id = 1; b.descs[0].arb_prio = 0;
    b.descs[0].n_events = AUTO_SEQ_N_EVENTS;
    b.descs[0].budget_max_events = 0; b.descs[0].progress_window = 0;
    b.regions[0].region_id = 0;
    b.regions[0].capacity_words = AUTO_SEQ_N_WORDS;
    b.regions[0].generation = 1;
    plen = seq_begin_encode(&b, payload, sizeof(payload));
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload, plen);
    glue_rx_frame(frame, fl);

    /* SEQ_DATA（全レコード一括） */
    payload[0] = SEQ_SUB_DATA;
    seq_put_u32(payload + 1, 0);
    seq_put_u16(payload + 5, (uint16_t) AUTO_SEQ_N_EVENTS);
    memcpy(payload + 7, recs, sizeof(recs));
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload,
                         7u + (uint32_t) sizeof(recs));
    glue_rx_frame(frame, fl);

    /* SEQ_RDATA（全語一括） */
    payload[0] = SEQ_SUB_RDATA;
    seq_put_u16(payload + 1, 0);
    seq_put_u32(payload + 3, 0);
    seq_put_u16(payload + 7, (uint16_t) AUTO_SEQ_N_WORDS);
    memcpy(payload + 9, word_bytes, sizeof(word_bytes));
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload,
                         9u + (uint32_t) sizeof(word_bytes));
    glue_rx_frame(frame, fl);

    /* SEQ_END */
    payload[0] = SEQ_SUB_END;
    seq_put_u32(payload + 1, AUTO_SEQ_N_EVENTS);
    seq_put_u32(payload + 5, AUTO_SEQ_N_WORDS);
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_SEQ, payload, 9u);
    glue_rx_frame(frame, fl);
}

/* START フレームの投入（確定 CRC の提示。glue 側で
 * sim_app_start が走る）。表投入（auto_seq_feed_table）が
 * 保存した s_auto_table_crc／s_auto_data_crc を使う。
 * 投入の直前に、呼び出し側（auto_seq_task）が MON1 の
 * 1 秒点灯による送信開始の合図を挟む */
static void auto_seq_feed_start(void)
{
    static uint8_t frame[SEQ_MAX_PAYLOAD + SEQ_FRAME_OVERHEAD]
        __attribute__((section(".dtcm_bss")));
    static uint8_t payload[SEQ_MAX_PAYLOAD]
        __attribute__((section(".dtcm_bss")));
    uint32_t fl;

    seq_put_u32(payload + 0, s_auto_table_crc);
    seq_put_u32(payload + 4, s_auto_data_crc);
    fl = seq_frame_build(frame, sizeof(frame), SEQ_TYPE_START, payload, 8u);
    glue_rx_frame(frame, fl);

    s_auto_seq_state = 1;
}

static StaticTask_t s_auto_thread_tcb;
static StackType_t  s_auto_thread_stack[1024U]
    __attribute__((section(".dtcm_bss"), aligned(8)));

/* 自律提示タスク：グルーの初期化とフレーム投入を行い、以後は
 * UDP シムの受信タスクと同じく glue_poll を周期駆動する
 * （実行完了の検出と後処理のため。優先度もシムと同じ 2） */
static void auto_seq_task(void * pvParameters)
{
    (void) pvParameters;
    glue_init();
    auto_seq_feed_table();

    /* 送信開始の合図（2026-12-05、使用者の指示）：表の投入が
     * 済み、START を投入する直前に、MON1 を 1 秒間点灯させて
     * から消し、その後に送信を始める。見える順序は
     * MON1 点灯 → 1 秒 → 消灯 → 送信開始 */
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_08_PIN_09,
                             BSP_IO_LEVEL_HIGH);
    vTaskDelay(pdMS_TO_TICKS(1000U));
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_08_PIN_09,
                             BSP_IO_LEVEL_LOW);

    auto_seq_feed_start();
    for (;;)
    {
        glue_poll();
        vTaskDelay(pdMS_TO_TICKS(20U));
    }
}

static void auto_seq_create(void)
{
    (void) xTaskCreateStatic(auto_seq_task, "auto_seq", 1024U, NULL, 2U,
                             s_auto_thread_stack, &s_auto_thread_tcb);
}
#endif /* BUSSIM_AUTO_SEQ */

void hal_entry(void)
{
    /* 共通初期化（rtos_startup_common_init → g_hal_init）は生成
     * コード net_thread_func が net_thread_entry の前に完了して
     * いる。かつて本関数の先頭で再度呼んでいたが、共通初期化
     * セマフォは初回に消費され、二度目の呼び出しは永久に待ち
     * 続けて起動が進まなかった（2026-11-23 工程5の実測で確定：
     * s_boot_stage=0 のまま Idle タスクのみ動作）。呼んでは
     * ならない。 */

    /* ピン設定の適用（段階 0）：生成されたピン表 g_bsp_pin_cfg を
     * ここで適用する。g_common_init() は空であり、プロジェクト内の
     * どこからも R_IOPORT_Open が呼ばれていなかったため、全ピンが
     * リセット状態（汎用入力）のままとなり、Ethernet の RMII／
     * MDIO ピンが周辺機能に接続されず段階 4 が時間切れした
     * （2026-11-23 工程5の実測とソース解析で確定）。生成ファイルは
     * 変更せず、ユーザーコード側のここで適用する。 */
    s_boot_stage = 0;
    if (R_IOPORT_Open(&g_ioport_ctrl, &g_bsp_pin_cfg) != FSP_SUCCESS)
    {
        s_boot_result = BOOT_ERR_IOPORT_OPEN;
        for (;;) { /* ピン設定の失敗：停止を明示する */ }
    }

    /* LED 点灯（起動表示）：ピン設定の適用後に MON1（P809）と
     * MON2（P813）を点灯する。ここでは止めずに起動を続ける。
     * 以後は MON 表示スレッドが両ピンを引き継ぐ */
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_08_PIN_09, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_08_PIN_13, BSP_IO_LEVEL_HIGH);

    s_boot_stage = 1;
    int drc = backend_ra8d_region_define(0, s_region0_words, 32768U);
    if (drc != 0)
    {
        s_boot_result = drc;
        for (;;) { /* 領域登録の失敗：停止を明示する */ }
    }

    s_boot_stage = 2;
    int rc = sim_app_init(s_engine_storage, sizeof(s_engine_storage),
                          s_boot_seqs, 1U, NULL, 0U, s_boot_regions, 1U);
    s_boot_result = rc;
    if (rc != 0)
    {
        /* 初期化失敗（バックエンドの FSP 初期化失敗は -7。
         * 内訳は backend_ra8d_init_error() に残っている）。
         * 無言で進まず、ここで停止を明示する */
        for (;;) { }
    }

    /* ネットワーク初期化：FreeRTOS+TCP（静的 IP、MAC は生成物
     * g_ether0_mac_address）。IP タスクはスタック側が生成する。
     * エンジン側は START フレームを受けなければ提示を開始
     * しないため、本段階とシム起動が済むまで通常動作には
     * 入らない */
    s_boot_stage = 3;
    if (net_init() != 0)
    {
        s_boot_result = BOOT_ERR_NET_INIT;
        for (;;) { /* ネットワーク初期化の失敗：停止を明示する */ }
    }

    /* UDP 受信タスクと媒体シムの起動。start が 0 を返すのは
     * 受信タスクがソケット生成・bind を終えた（LISTENING）
     * 場合だけであり、失敗（-2）・時間切れ（-3）はいずれも
     * ここで停止する。内訳は ra8d_udp_shim_status() に残る。
     * 以後は shim_rx_task が glue_rx_frame / glue_poll を駆動
     * し、PC → UDP 受信 → SEQ 復元 → 表登録 → engine_task →
     * バス提示 → EXECLOG → UDP 送信の経路が閉じる */
    s_boot_stage = 4;
#if BUSSIM_AUTO_SEQ
    /* 自律提示モードでは UDP シムを起動しない（LAN 未接続が
     * 前提であり、LISTENING 到達はあり得ない）。失敗停止には
     * 入らずステージ 5 へ進む。シムの状態は NOT_STARTED の
     * ままとなり、通常起動と区別できる。提示の投入は
     * ステージ 5 の後に生成する自律タスクが行う */
    s_boot_result = 0;
#else
    if (ra8d_udp_shim_start() != 0)
    {
        s_boot_result = BOOT_ERR_SHIM_START;
        ra8d_udp_shim_status_t shim_status;
        ra8d_udp_shim_status(&shim_status);
        s_boot_shim_status = shim_status;

        /* PHY 診断の取得（上の s_phy_diag_*／s_phy_scan_* への注記）。
         * 失敗ループに入る前に 1 回だけ読み取る。読み取り専用であり、
         * 起動結果の値（s_boot_result 等）は変更しない。取得中は
         * クリティカルセクションで割り込みを止め、リンク監視タスクの
         * MDIO 操作と重ならないようにする（PHY 読み取りは CPU 内の
         * 待ちループのみで完結する） */
        taskENTER_CRITICAL();
        for (uint32_t i = 0; i < PHY_DIAG_N; i++)
        {
            uint32_t v = 0U;
            fsp_err_t e = R_ETHER_PHY_Read(&g_ether_phy0_ctrl, s_phy_diag_regs[i], &v);
            s_phy_diag_err[i] = (int32_t) e;
            s_phy_diag_val[i] = v;
        }

        /* MCU 側の写し（ETHERC0、EDMAC、ピン機能設定） */
        {
            R_ETHERC0_Type * p_etherc = (R_ETHERC0_Type *) g_ether0_ctrl.p_reg_etherc;
            s_phy_diag_etherc[0] = p_etherc->ECMR;
            s_phy_diag_etherc[1] = p_etherc->ECSR;
            s_phy_diag_etherc[2] = p_etherc->ECSIPR;
            s_phy_diag_etherc[3] = p_etherc->PIR;
            s_phy_diag_etherc[4] = p_etherc->PSR;

            R_ETHERC_EDMAC_Type * p_edmac = (R_ETHERC_EDMAC_Type *) g_ether0_ctrl.p_reg_edmac;
            s_phy_diag_edmac[0] = p_edmac->EESR;
            s_phy_diag_edmac[1] = p_edmac->EDTRR;
            s_phy_diag_edmac[2] = p_edmac->EDRRR;

            s_phy_diag_pfs[0] = R_PFS->PORT[4].PIN[1].PmnPFS;
            s_phy_diag_pfs[1] = R_PFS->PORT[4].PIN[2].PmnPFS;
            s_phy_diag_pfs[2] = R_PFS->PORT[4].PIN[3].PmnPFS;
        }

        /* PHY アドレス走査。設定を作業コピーへ移し、制御ブロックの
         * 参照先を差し替えて読む。終了時に参照先を元へ戻す */
        s_phy_diag_cfg_addr = g_ether_phy0_ctrl.p_ether_phy_cfg->phy_lsi_address;
        {
            ether_phy_cfg_t scan_cfg = *g_ether_phy0_ctrl.p_ether_phy_cfg;
            ether_phy_cfg_t const * saved_cfg = g_ether_phy0_ctrl.p_ether_phy_cfg;
            g_ether_phy0_ctrl.p_ether_phy_cfg = &scan_cfg;
            for (uint32_t a = 0; a < 32U; a++)
            {
                uint32_t v = 0U;
                scan_cfg.phy_lsi_address = (uint8_t) a;
                fsp_err_t e = R_ETHER_PHY_Read(&g_ether_phy0_ctrl, 2U, &v);
                s_phy_scan_err[a] = (int32_t) e;
                s_phy_scan_val[a] = v;
            }
            g_ether_phy0_ctrl.p_ether_phy_cfg = saved_cfg;
        }
        s_phy_diag_done = 1U;
        taskEXIT_CRITICAL();

        for (;;) { /* シム起動の失敗：停止を明示する */ }
    }
#endif /* BUSSIM_AUTO_SEQ */

    s_boot_stage = 5;
    s_boot_result = 0;

#if BUSSIM_AUTO_SEQ
    /* 自律提示タスクの生成（投入と glue_poll の周期駆動） */
    auto_seq_create();
#endif

#if BUSSIM_RX_STUB
    /* RA8P レシーバ・スタブスレッドの生成（バス I/O 経由の取り込み） */
    rx_stub_create();
#endif

    /* リンク処理（2026-12-04、実機で判明）：FSP イーササンプル
     * （ap_ra8d_0a_ether_sample）の net_thread は isNetworkUp()
     * の中で R_ETHER_LinkProcess を周期的に呼び、リンク状態を
     * スタックへ伝えている。本プロジェクトにはそれを呼ぶ
     * タスクが無く、リンクアップが伝わらないため
     * FreeRTOS_IsNetworkUp() が立たず、UDP シムの受信タスクが
     * 起動待ちから進まなかった（ping 応答と gratuitous ARP の
     * 繰り返しだけが見える状態）。サンプルと同じく、起動
     * スレッドが 100 ms 周期で呼び続ける */
    for (;;)
    {
        /* R_ETHER_Open の完了前に LinkProcess を呼ぶと、未設定の
         * p_ether_cfg（NULL）の参照で例外になる（2026-12-05 実機で
         * 確認。パラメータチェック無効のためドライバ側の検査も
         * 働かない）。Open はレジスタポインタを設定した後に
         * p_ether_cfg を設定するので、それを使用可能の印とする
         * （ETHER_OPEN はドライバ内部の定義で公開されていない） */
        if (NULL != g_ether0_ctrl.p_ether_cfg)
        {
            (void) R_ETHER_LinkProcess(&g_ether0_ctrl);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* main.c から呼ばれる起動スレッド生成（生成コードのパターン） */
static StaticTask_t s_hal_thread_tcb;
/* 起動スレッドのスタック。CPU だけが使うため DTCM
 * （.dtcm_bss、BSP 起動時にゼロ初期化）に置く（r10） */
static StackType_t  s_hal_thread_stack[1024U]
    __attribute__((section(".dtcm_bss"), aligned(8)));
TaskHandle_t        g_hal_thread;

/* hal_entry は FSP 慣例で void (void) のため、TaskFunction_t
 * （void (void *)）に合わせるラッパを介して生成する */
static void sim_thread_entry(void * pvParameters)
{
    (void) pvParameters;
    hal_entry();
}

/* MON 表示（実機の目視確認用。2026-12-05 に使用者の指示で
 * 2 本を別々に割り当てた。送信開始直前の MON1 の 1 秒点灯
 * （合図）は auto_seq_task 側が START 投入の前に行う）：
 *   MON1（P809）… 提示中は点灯、停止・終了で消灯。
 *     提示中＝エンジンが開始し、内蔵シーケンスの全語がまだ
 *     供給し終わっていない状態（滞留も含む）
 *   MON2（P813）… 転送中は消灯。内蔵シーケンスの全語が
 *     供給し終わったら点灯し、リセットまで点灯し続ける
 *     （ラッチ。終了状態を残すため）
 * 定常の終了状態：提示中・滞留＝MON1 点灯／MON2 消灯、
 * 全語送信済み＝MON1 消灯／MON2 点灯。
 * 本タスクは 50 ms ごとに backend_ra8d_status を読むだけ
 * であり、割込み側には何も足さない。判定は累積カウンタ
 * （presents_started／words_served）に基づく。
 * 両ピンは pin_data.c で GPIO 出力（初期 Low）に設定済み。
 * IOPORT 未 Open の間は書き込みが失敗するが、戻り値は無視する */
static StaticTask_t s_mon_thread_tcb;
static StackType_t  s_mon_thread_stack[256U]
    __attribute__((section(".dtcm_bss"), aligned(8)));

static void mon_thread_entry(void * pvParameters)
{
    (void) pvParameters;
    bool all_sent = false;

    for (;;)
    {
        backend_ra8d_status_t bst;
        backend_ra8d_status(&bst);
#if BUSSIM_AUTO_SEQ
        if (bst.words_served >= AUTO_SEQ_N_WORDS)
        {
            all_sent = true;
        }
        bool in_progress = !all_sent &&
            ((bst.flag_state != 0) || (bst.words_served > 0U) ||
             (bst.presents_started > 0U));
#else
        bool in_progress = (bst.flag_state != 0);
#endif
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_08_PIN_09,
                                 in_progress ? BSP_IO_LEVEL_HIGH
                                             : BSP_IO_LEVEL_LOW);
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_08_PIN_13,
                                 all_sent ? BSP_IO_LEVEL_HIGH
                                          : BSP_IO_LEVEL_LOW);
        vTaskDelay(pdMS_TO_TICKS(50U));
    }
}

void sim_thread_create(void);

void sim_thread_create(void)
{
    g_hal_thread = xTaskCreateStatic(sim_thread_entry, "sim", 1024U, NULL,
                                     configMAX_PRIORITIES - 1U,
                                     s_hal_thread_stack, &s_hal_thread_tcb);
    (void) xTaskCreateStatic(mon_thread_entry, "mon", 256U, NULL, 1U,
                             s_mon_thread_stack, &s_mon_thread_tcb);
}
