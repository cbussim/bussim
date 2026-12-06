/*
 * board_ra8p.c -- 対抗側（RA8P）ボード層の実装
 *
 * FSP（hal_data.h の生成インスタンス）、FreeRTOS+TCP、Cortex-M85 の
 * DWT に触るのはこのファイルだけに閉じる。
 *
 * 前提（configuration.xml 側で必要な設定。design.md §4.3／§4.4）：
 *   - 外部バス：A0–A13／D0–D15／RD／CS をバス機能へ割り当てる。
 *     CS0 の CSC レジスタ設定は FSP 6.2.0 の configuration.xml に
 *     設定項目が無いため、board_cs0_init() でユーザ側初期化する
 *     （値の根拠は同関数のコメント参照）。読みペースの細かい模擬は
 *     ソフトウェイト（board_set_pace_cycles）が担う。
 *     P-14 確定（2026-11-28）：CS0 ベース 0x60000000、読取オフセット 0x0000
 *   - 外部割込み（BUSSIM_IRQ_ENABLED=1 のときだけ必要）：IRQ0（P400、
 *     CN2.11）→インスタンス名 g_sector_irq、コールバック
 *     sector_irq_callback。IRQ2（P100、CN3.24）→ g_reply_irq、
 *     コールバック reply_irq_callback。既定（無効）では未配線・
 *     インスタンス無しでもポーリング経路だけでビルドが成立する
 *   - IOPORT：ヘルスチェック要求／応答のGPIOピン（TODO(P-20)）
 *   - Ethernet ch0（RMAC）＋ FreeRTOS+TCP。IPは .201 に変更
 *     （board_ra8p.h の注意書き参照）
 *
 * 任意：BUSMOCK_RX_ENABLE_GPT を定義すると、サンプル（timer_pwm）の
 * 型で GPT g_timer を開くフックが有効になる。波形のハードウェア生成が
 * 必要になったら（P-16〜P-21）この経路を使う。既定は無効。
 */

#include "board_ra8p.h"

#include <string.h>

#include "hal_data.h"          /* FSP生成：g_ioport_ctrl（g_sector_irq / g_reply_irq は BUSSIM_IRQ_ENABLED=1 のときだけ存在する） */
#include "FreeRTOS.h"
#include "task.h"              /* board_wait_data_ready のブロッキング待ち用 */
#include "FreeRTOS_IP.h"       /* FreeRTOS+TCP */
#include "FreeRTOS_Sockets.h"

#if (BUSMOCK_RX_READY_MODE == 2) && !BUSSIM_IRQ_ENABLED
 #error "BUSMOCK_RX_READY_MODE=2 judges data-ready by the IRQ2 counter, so BUSSIM_IRQ_ENABLED must be 1"
#endif

/* ------------------------------------------------------------------ */
/* DWTサイクルカウンタ（Cortex-M共通レジスタを直接触る。CMSIS非依存）  */
/* ------------------------------------------------------------------ */

#define REG_DEMCR        (*(volatile uint32_t *) 0xE000EDFCu)
#define REG_DWT_CTRL     (*(volatile uint32_t *) 0xE0001000u)
#define REG_DWT_CYCCNT   (*(volatile uint32_t *) 0xE0001004u)
#define DEMCR_TRCENA     (1u << 24)
#define DWT_CYCCNTENA    (1u << 0)

static void board_dwt_start(void)
{
    REG_DEMCR    |= DEMCR_TRCENA;
    REG_DWT_CYCCNT = 0u;
    REG_DWT_CTRL  |= DWT_CYCCNTENA;
}

uint32_t board_cycle_now(void)
{
    return REG_DWT_CYCCNT;
}

uint32_t board_us_to_cycles(uint32_t us)
{
    /* 1 GHzなら 1 µs = 1000 サイクル。乗算の溢れに注意（us は小さい前提） */
    return us * (BUSMOCK_RX_CPU_HZ / 1000000u);
}

uint32_t board_cycles_to_us(uint32_t cycles)
{
    return cycles / (BUSMOCK_RX_CPU_HZ / 1000000u);
}

/* ------------------------------------------------------------------ */
/* バスマスタ読み取り                                                  */
/* ------------------------------------------------------------------ */

static volatile uint16_t * s_read_ptr =
    (volatile uint16_t *) (uintptr_t) (BUSMOCK_RX_CS_BASE); /* 既定：語アドレス0 */
static uint32_t s_pace_cycles = 0u;

void board_set_read_addr(uint32_t word_addr)
{
    s_read_ptr = (volatile uint16_t *) (uintptr_t) (BUSMOCK_RX_CS_BASE + (word_addr * 2u));
}

uint16_t board_bus_read_word(void)
{
    uint32_t t0 = board_cycle_now();
    uint16_t w  = *s_read_ptr;
    if (s_pace_cycles != 0u)
    {
        /* ソフトウェイト：読み開始から pace サイクル経過するまで待つ。
         * uint32の差分なのでCYCCNTのラップ（1 GHzで約4.3秒）を跨いでも正しい。 */
        while ((board_cycle_now() - t0) < s_pace_cycles)
        {
            __asm volatile ("nop");
        }
    }
    return w;
}

void board_set_pace_cycles(uint32_t cycles)
{
    s_pace_cycles = cycles;
}

uint32_t board_get_pace_cycles(void)
{
    return s_pace_cycles;
}

/* ------------------------------------------------------------------ */
/* データ有無とFLAG（P-13／P-24）                                      */
/* ------------------------------------------------------------------ */

#if (BUSMOCK_RX_READY_MODE == 2)
static volatile uint32_t s_reply_irq_seen = 0u;
#endif

bool board_data_ready(void)
{
#if (BUSMOCK_RX_READY_MODE == 1)
    /* TODO(P-13): FLAGの実位置が確定したら下記の仮置きを差し替える */
    volatile uint16_t * flag_ptr =
        (volatile uint16_t *) (uintptr_t) (BUSMOCK_RX_CS_BASE + (BUSMOCK_RX_FLAG_ADDR * 2u));
    return ((*flag_ptr >> BUSMOCK_RX_FLAG_BIT) & 0x1u) != 0u;
#elif (BUSMOCK_RX_READY_MODE == 2)
    extern volatile uint32_t g_reply_irq_count;
    return g_reply_irq_count != s_reply_irq_seen;
#else
    return true; /* MODE 0：常時読み。送信側（GPIOスレーブ）が読みに追随する */
#endif
}

/* ------------------------------------------------------------------ */
/* ブロッキング待ち（読取スレッド用）                                  */
/* ------------------------------------------------------------------ */

static TaskHandle_t s_reader_task = NULL;

void board_set_reader_task(void * task_handle)
{
    s_reader_task = (TaskHandle_t) task_handle;
}

bool board_wait_data_ready(uint32_t timeout_ms)
{
#if (BUSMOCK_RX_READY_MODE == 2)
    /* IRQ2 のタスク通知で起きる。通知は reply_irq_callback が送る。
     * 先にカウンタ差分でも確認し、通知を取りこぼしても止まらない。 */
    if (board_data_ready())
    {
        return true;
    }
    (void) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return board_data_ready();
#elif (BUSMOCK_RX_READY_MODE == 1)
    /* FLAG には割込み源が無いため、1 tick 寝ては見直す形で待つ。
     * タスクはディレイ中ブロックされるので、他スレッドは飢えない。 */
    TickType_t start = xTaskGetTickCount();
    TickType_t limit = pdMS_TO_TICKS(timeout_ms);
    for (;;)
    {
        if (board_data_ready())
        {
            return true;
        }
        if ((xTaskGetTickCount() - start) >= limit)
        {
            return false;
        }
        vTaskDelay(1u);
    }
#else
    (void) timeout_ms;
    return true; /* MODE 0：常時データ有り（フラッド測定の主経路） */
#endif
}

void board_data_clear(void)
{
#if (BUSMOCK_RX_READY_MODE == 1)
    /* TODO(P-13/P-24): MPU側でFLAGをオフする実手順は本番資料で確定。
     * 仮置きとして読み捨てのみ（実クリア書き込みは行わない）。 */
    volatile uint16_t * flag_ptr =
        (volatile uint16_t *) (uintptr_t) (BUSMOCK_RX_CS_BASE + (BUSMOCK_RX_FLAG_ADDR * 2u));
    (void) *flag_ptr;
#elif (BUSMOCK_RX_READY_MODE == 2)
    extern volatile uint32_t g_reply_irq_count;
    s_reply_irq_seen = g_reply_irq_count;
#else
    /* MODE 0：クリアすべきFLAGは無い */
#endif
}

/* ------------------------------------------------------------------ */
/* 割込み（IRQ0セクタ受信 R-03／IRQ2は参考カウント）                   */
/* コールバック名は configuration.xml の Callback 設定と一致させる。   */
/* カウンタ自体は FSP に依存しないため常時定義し、ポーリング動作時も   */
/* board_sector_count()／board_reply_irq_count() が 0 を返す形にする。  */
/* FSP の型・インスタンスに依存するコールバックは BUSSIM_IRQ_ENABLED   */
/* のときだけコンパイルする（未配線・インスタンス無しでもビルド成立）。*/
/* ------------------------------------------------------------------ */

volatile uint32_t g_sector_irq_count   = 0u;
volatile uint32_t g_reply_irq_count    = 0u;

#if BUSSIM_IRQ_ENABLED
static volatile uint32_t s_sector_last_cycle = 0u;

void sector_irq_callback(external_irq_callback_args_t * p_args)
{
    (void) p_args;
    g_sector_irq_count++;
    s_sector_last_cycle = board_cycle_now();
}

void reply_irq_callback(external_irq_callback_args_t * p_args)
{
    (void) p_args;
    g_reply_irq_count++;
    if (s_reader_task != NULL)
    {
        /* MODE 2 のブロッキング待ち（board_wait_data_ready）を起こす */
        BaseType_t higher_woken = pdFALSE;
        vTaskNotifyGiveFromISR(s_reader_task, &higher_woken);
        portYIELD_FROM_ISR(higher_woken);
    }
}
#endif /* BUSSIM_IRQ_ENABLED */

uint32_t board_sector_count(void)
{
    return g_sector_irq_count;
}

uint32_t board_reply_irq_count(void)
{
    return g_reply_irq_count;
}

/* ------------------------------------------------------------------ */
/* ヘルスチェック線（GPIO。ピンと極性は TODO(P-20)）                   */
/* ------------------------------------------------------------------ */

static void board_hc_req_write(bool assert_level)
{
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl,
                             (bsp_io_port_pin_t) BUSMOCK_RX_HC_REQ_PIN,
                             assert_level ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW);
}

static bool board_hc_resp_read(void)
{
    bsp_io_level_t level = BSP_IO_LEVEL_LOW;
    (void) R_IOPORT_PinRead(&g_ioport_ctrl,
                            (bsp_io_port_pin_t) BUSMOCK_RX_HC_RESP_PIN,
                            &level);
    return (level == BSP_IO_LEVEL_HIGH);
}

bool board_hc_transact(uint32_t timeout_cycles, uint32_t * elapsed_cycles)
{
    uint32_t t0;
    board_hc_req_write(true);
    t0 = board_cycle_now();
    for (;;)
    {
        uint32_t now = board_cycle_now();
        if (board_hc_resp_read())
        {
            if (elapsed_cycles != NULL)
            {
                *elapsed_cycles = now - t0;
            }
            board_hc_req_write(false);
            return true;
        }
        if ((now - t0) >= timeout_cycles)
        {
            board_hc_req_write(false);
            return false;
        }
    }
}

/* ------------------------------------------------------------------ */
/* 報告用UDP（FreeRTOS+TCP）                                           */
/* ------------------------------------------------------------------ */

static Socket_t s_report_socket = FREERTOS_INVALID_SOCKET;

bool board_udp_open(void)
{
    if (s_report_socket != FREERTOS_INVALID_SOCKET)
    {
        return true;
    }
    s_report_socket = FreeRTOS_socket(FREERTOS_AF_INET,
                                      FREERTOS_SOCK_DGRAM,
                                      FREERTOS_IPPROTO_UDP);
    return (s_report_socket != FREERTOS_INVALID_SOCKET);
}

bool board_udp_send(const void * data, uint32_t len)
{
    struct freertos_sockaddr addr;
    BaseType_t sent;

    if (s_report_socket == FREERTOS_INVALID_SOCKET)
    {
        return false;
    }
    memset(&addr, 0, sizeof addr);
    addr.sin_addr = FreeRTOS_inet_addr(BUSMOCK_RX_REPORT_IP);
    addr.sin_port = FreeRTOS_htons(BUSMOCK_RX_REPORT_PORT);

    sent = FreeRTOS_sendto(s_report_socket, data, (size_t) len, 0,
                           &addr, (socklen_t) sizeof addr);
    return (sent == (BaseType_t) len);
}

/* ------------------------------------------------------------------ */
/* キャプチャリングバッファ（内蔵RAM配置。工程9a案B、2026-11-28：    */
/* SDRAMを使わない構成にするため、配置指定は付けず通常の .bss に置く。 */
/* 件数・サイズは従来どおり 2,048件・28,672バイトを維持する）          */
/* ------------------------------------------------------------------ */

#define BUSMOCK_RX_CAPTURE_MSGS   (2048u)

static uint16_t s_capture[BUSMOCK_RX_CAPTURE_MSGS * BUSMOCK_MSG_WORDS];
static volatile uint32_t s_capture_head = 0u; /* 次に書く位置（件数でもある） */

void board_capture_push(const uint16_t msg[BUSMOCK_MSG_WORDS])
{
    uint32_t slot = s_capture_head % BUSMOCK_RX_CAPTURE_MSGS;
    memcpy(&s_capture[slot * BUSMOCK_MSG_WORDS], msg,
           BUSMOCK_MSG_WORDS * sizeof(uint16_t));
    s_capture_head++;
}

uint32_t board_capture_count(void)
{
    return s_capture_head;
}

bool board_capture_peek(uint32_t back, uint16_t msg_out[BUSMOCK_MSG_WORDS])
{
    uint32_t stored = (s_capture_head < BUSMOCK_RX_CAPTURE_MSGS)
                      ? s_capture_head : BUSMOCK_RX_CAPTURE_MSGS;
    uint32_t idx;
    if (back >= stored)
    {
        return false;
    }
    idx = (s_capture_head - 1u - back) % BUSMOCK_RX_CAPTURE_MSGS;
    memcpy(msg_out, &s_capture[idx * BUSMOCK_MSG_WORDS],
           BUSMOCK_MSG_WORDS * sizeof(uint16_t));
    return true;
}

/* ------------------------------------------------------------------ */
/* 任意：GPT g_timer（サンプルの timer_pwm の型。既定は無効）          */
/* ------------------------------------------------------------------ */

#ifdef BUSMOCK_RX_ENABLE_GPT
static bool s_gpt_opened = false;

static void board_gpt_open(void)
{
    /* インスタンス名は g_timer（sample-mapping-an2009.md の RA8P 差分）。
     * 周期・分周（TPCS）・ピンは configuration.xml 側の設定が本体。 */
    if (!s_gpt_opened)
    {
        (void) g_timer.p_api->open(g_timer.p_ctrl, g_timer.p_cfg);
        (void) g_timer.p_api->start(g_timer.p_ctrl);
        s_gpt_opened = true;
    }
}
#endif /* BUSMOCK_RX_ENABLE_GPT */

/* ------------------------------------------------------------------ */
/* CS0（CSC）初期化                                                    */
/*                                                                     */
/* 根拠：RA8P1 グループ ユーザーズマニュアル ハードウェア編 第15章     */
/* （ Buses。節番号は Rev.1.00 英文版 R01UH1064EJ0100 のもの。         */
/*  レジスタ配置は FSP 6.2.0 デバイスヘッダ R7KA8P1KF_core0.h の      */
/*  R_BUS 定義でも一致を確認した）                                     */
/*   - FSP 6.2.0 の configuration.xml に CSC の設定項目は無く、BSP     */
/*     起動処理（R_BSP_SdramInit）も SDRAM レジスタのみで CSC には    */
/*     触れない（ベンチPCプロジェクトの生成コード／BSP で確認）。      */
/*     よって CS0 は本関数でユーザ側初期化する。                       */
/*   - リセット後の CS0CR は EXENB=1 かつ BSIZE=01b（32ビットバス）   */
/*     で、配線済みの16ビットバス（D0–D15）と一致しない（§15.3.5）。  */
/*     BSIZE は EXENB=1 の間は書換え不可で、EXENB と同時なら書ける。  */
/*     また CSC 各レジスタは外部バスアクセス中は書けない（§15.3.8〜   */
/*     §15.3.10 の注記）。初回バスアクセス前に呼ぶ本初期化は両条件を   */
/*     満たす。手順は EXENB=0 → MOD／WCR1／WCR2 → CR（EXENB=1）順。  */
/*   - BCLK は PLL1P 1 GHz の /12 ＝ 83.33 MHz（bsp_clock_cfg.h の     */
/*     BSP_CFG_BCLK_DIV=/12）で、1サイクル＝12 ns。工程9a案Bで        */
/*     データシート表2.57 条件1（CSC単独）の BCLK 上限 120 MHz に     */
/*     適合させた値（CS0ウェイトのレジスタ値は変更しない）。          */
/*   - ウェイト：接続先（シミュレーター RA8D 側）は RD 立下り割込みで */
/*     語を進める µs 級の相手のため、ハードウェアで取れる最大まで     */
/*     大きく取る（初期値の立て方としての方針）。CSRWAIT=31 のとき    */
/*     リードサイクルは CSRWAIT＋1（Tend）＋CSROFF(7)＝39サイクル     */
/*     ＝468 ns、RD アサート幅は (CSRWAIT－RDON＋1)＝32サイクル       */
/*     ＝384 ns（いずれも BCLK 83.33 MHz・周期12 ns での計算値。      */
/*     §15.5.1 図15.4 のサイクル構成より）。µs 級までの     */
/*     引き延ばしは CSC では届かず、50 µs／語の供給ペースは従来どおり */
/*     ソフトウェイトが担う。本値は実機計測で詰める初期値である。     */
/*   - 制約照合（§15.3.9／§15.3.10 の注記）：リードは                 */
/*     CSON(0) ≤ RDON(0) ≤ CSRWAIT(31)、ライトは                       */
/*     1 ≤ WDON(1) ≤ WRON(1) ≤ CSWWAIT(31) かつ CSON(0) ≤ WRON(1)、   */
/*     WDOFF(0) ≤ CSWOFF(0) をすべて満たす。ページ系ウェイトは        */
/*     ページアクセス無効（MOD の PRENB／PWENB＝0）のため不活性で、   */
/*     リセット値 7 のままにする。                                     */
/*   - SDRAM は使わない（工程9a案B）：BSP_CFG_SDRAM_ENABLED=0、     */
/*     SDCLK出力は無効、BCLKA は PLL2Q 800 MHz の /8 ＝ 100 MHz、     */
/*     EBCLK 端子出力は BCLK の /2 ＝ 41.67 MHz。適用条件はデータ     */
/*     シート表2.57 条件1（CSC単独）であり、CSC と SDRAMC の同時     */
/*     使用時の注記（§15.3.5／§15.3.11）は対象外になる。              */
/* ------------------------------------------------------------------ */

static void board_cs0_init(void)
{
    /* EXENB=0 にしてから各レジスタを設定し、最後に EXENB=1＋BSIZE で有効化 */
    R_BUS->CSb[0].CR   = 0u;
    R_BUS->CSa[0].MOD  = 0u; /* WRMOD=0 バイトストローブ、EWENB=0 外部WAIT無効、
                              * PRENB=0／PWENB=0 ページ無効（通常アクセスのみ）、
                              * PRMOD=0（§15.3.8。すべてリセット値と同値で意図を明示） */
    R_BUS->CSa[0].WCR1 = (31u << R_BUS_CSa_WCR1_CSRWAIT_Pos) |
                         (31u << R_BUS_CSa_WCR1_CSWWAIT_Pos) |
                         (7u  << R_BUS_CSa_WCR1_CSPRWAIT_Pos) |
                         (7u  << R_BUS_CSa_WCR1_CSPWWAIT_Pos);
    R_BUS->CSa[0].WCR2 = (0u << R_BUS_CSa_WCR2_CSON_Pos) |
                         (1u << R_BUS_CSa_WCR2_WDON_Pos) |
                         (1u << R_BUS_CSa_WCR2_WRON_Pos) |
                         (0u << R_BUS_CSa_WCR2_RDON_Pos) |
                         (0u << R_BUS_CSa_WCR2_AWAIT_Pos) |
                         (0u << R_BUS_CSa_WCR2_WDOFF_Pos) |
                         (0u << R_BUS_CSa_WCR2_CSWOFF_Pos) |
                         (7u << R_BUS_CSa_WCR2_CSROFF_Pos);
    R_BUS->CSb[0].CR   = (1u << R_BUS_CSb_CR_EXENB_Pos); /* BSIZE=00b 16ビット、
                              * EMODE=0 リトルエンディアン、MPXEN=0 セパレートバス（§15.3.5） */
}

/* ------------------------------------------------------------------ */
/* 初期化                                                              */
/* ------------------------------------------------------------------ */

void board_init(void)
{
    board_cs0_init(); /* 初回バスアクセスより前に CS0 を有効化する */
    board_dwt_start();
    board_hc_req_write(false); /* 要求線は非アサートで始める */

#if BUSSIM_IRQ_ENABLED
    /* 外部割込みの開始。コールバック登録は configuration.xml 側。
     * TODO: 割付・極性は P-05〜P-07（設定可能が原則）。 */
    (void) g_sector_irq.p_api->open(g_sector_irq.p_ctrl, g_sector_irq.p_cfg);
    (void) g_sector_irq.p_api->enable(g_sector_irq.p_ctrl);
    (void) g_reply_irq.p_api->open(g_reply_irq.p_ctrl, g_reply_irq.p_cfg);
    (void) g_reply_irq.p_api->enable(g_reply_irq.p_ctrl);
#endif /* BUSSIM_IRQ_ENABLED */

#ifdef BUSMOCK_RX_ENABLE_GPT
    board_gpt_open();
#endif
}
