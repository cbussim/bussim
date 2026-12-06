/*
 * board_ra8p.h -- 対抗側（RA8P）ボード層インターフェース
 *
 * FSP／FreeRTOS+TCP／レジスタに触る部分はすべて board_ra8p.c に隔離し、
 * 上位（bus_master_ra8p.c、recv_core.c）はこのヘッダだけを見る。
 * 土台は AN2018 ether_sample_ch0（FSP V6.2.0、FreeRTOS+TCP、tick 1000 Hz）。
 *
 * ボード固有の確定事項（資料より）：
 *   - GPTインスタンス名は g_timer（RA8D側の g_timer1 とは異なる）
 *   - SDRAMは使わない（工程9a案B、2026-11-28）。キャプチャ領域は
 *     内蔵RAM（通常の .bss）に置く。BSP_CFG_SDRAM_ENABLED=0 で
 *     SDRAM初期化は無効、SDCLK出力も無効
 *   - 自局IPはサンプル ch0 の 192.168.1.200 のままだと RA8Dシミュレーター
 *     と衝突するため、対抗側は 192.168.1.201 を使う（ch0プロジェクトの
 *     IP設定を変更すること。MAC読みのチャネルは ch0 のまま）
 *   - IRQ0（セクタ）＝P400（CN2.11）、IRQ2（リプライ）＝P100（CN3.24）
 *     （wiring.md より。コンフィギュレータの割付は TODO）
 *   - 外部バス：BCLK Div /12（＝83.33 MHz、周期12 ns）、EBCLK Div /2
 *     （＝41.67 MHz、周期24 ns）。工程9a案Bでデータシート表2.57
 *     条件1（CSC単独）に適合させた値。本番MPUの読みペースの模擬は主に
 *     バスウェイト設定（コンフィギュレータ）側で行う
 */
#ifndef BOARD_RA8P_H
#define BOARD_RA8P_H

#include <stdint.h>
#include <stdbool.h>

#include "busmock_params.h"

/* ------------------------------------------------------------------ */
/* 仮置き・TODO（本番資料／コンフィギュレータで確定させる）            */
/* ------------------------------------------------------------------ */

/* P-14 確定（2026-11-28、RA8P1 ユーザーズマニュアル第5章／第15章）：
 * 読取アドレスが乗る外部バス CS0 領域のベースは 0x60000000
 * （CS0 領域 0x6000_0000〜0x6100_0000、16 MB）。旧仮置きは
 * OSPI0 CS0 領域であり外部バス CS0 とは別領域のため使用しない。
 * 読み取りアドレスは本ベース＋オフセット 0x0000（BUS_FIFO_ADDR、語0）。 */
#define BUSMOCK_RX_CS_BASE        (0x60000000u)

/* TODO(P-13): FLAGの位置（アドレス／ビット）は本番資料で要確認。
 * READY_MODE=1 のときだけ参照する仮置き。 */
#define BUSMOCK_RX_FLAG_ADDR      (0x0000u)  /* 語アドレス */
#define BUSMOCK_RX_FLAG_BIT       (0u)

/* データ有無の判定方式：
 *   0 = 常時ポーリング（フラッド測定の主経路。送信側が読み速度に追随）
 *   1 = FLAG参照（P-13確定後に使う）
 *   2 = IRQ2受信カウンタの変化で判定（割込み駆動に寄せた形）
 * ビルド時定義で上書きできる（工程09の割込み組み込みでは
 * BUSSIM_IRQ_ENABLED=1 と併せて 2 を指定する）。 */
#ifndef BUSMOCK_RX_READY_MODE
#define BUSMOCK_RX_READY_MODE     (0)
#endif

/* 外部割込み（IRQ0セクタ／IRQ2リプライ）の有効化スイッチ。
 * 既定は無効：IRQ0／IRQ2 は未配線で、configuration.xml にも External IRQ
 * インスタンス（g_sector_irq／g_reply_irq）が無いため、ポーリング経路
 * （READY_MODE=0）だけでビルドと動作が成立する形にする（工程9a、
 * 2026-11-28。ポーリング先行設計の維持）。
 * 将来配線する際は、configuration.xml に External IRQ を2個追加したうえで
 * 本マクロを 1 にすること。IRQ依存コードは board_ra8p.c 内に残してある。 */
#ifndef BUSSIM_IRQ_ENABLED
#define BUSSIM_IRQ_ENABLED        (0)
#endif

/* TODO: コンフィギュレータのクロック設定に一致させること。
 * RA8Pサンプルは CPUCLK Div /1 ＝ 1 GHz（ether-sample-config-analysis）。 */
#define BUSMOCK_RX_CPU_HZ         (1000000000u)

/* TODO: ベンチのLAN計画に合わせる。報告先はPCアプリ。
 * （RA8Dサンプルの約束ではPC＝.201 だったが、本ベンチでは .201 を
 * 対抗側が使うため、PC側アドレスは別途決めてここへ反映すること） */
#define BUSMOCK_RX_REPORT_IP      "192.168.1.100"
#define BUSMOCK_RX_REPORT_PORT    (50011u)

/* ヘルスチェック線のピン割付（hc-100us-sample-design-2026-11-30 で決定）：
 * 要求 STC は RA8P の P101（CN3.23、GPIO 出力）→ RA8D の P510。
 * 応答 ANS は RA8D の P509 → RA8P の P100（CN3.24、本コードではポーリング読み）。
 * 極性は暫定：要求＝正論理レベル（アサート中ハイ）、応答＝ハイで応答あり。 */
#define BUSMOCK_RX_HC_REQ_PIN     (0x0101u)
#define BUSMOCK_RX_HC_RESP_PIN    (0x0100u)

/* ------------------------------------------------------------------ */
/* 初期化                                                              */
/* ------------------------------------------------------------------ */

/* DWTサイクルカウンタ開始、HC線の初期状態化、CS0（CSC）の初期化。
 * IRQ0/IRQ2の有効化は BUSSIM_IRQ_ENABLED=1 のときだけ行う。
 * FSP側の生成コード（ピン・バスの各設定）が前提。 */
void board_init(void);

/* ------------------------------------------------------------------ */
/* バスマスタ読み取り                                                  */
/* ------------------------------------------------------------------ */

/* 読取アドレス（語アドレス、P-14）を設定する。既定は0。 */
void board_set_read_addr(uint32_t word_addr);

/* 固定アドレスから1語読む。読み取りペース（ソフトウェイト）が設定されて
 * いれば、読み開始からそのサイクル数だけ待ってから戻る。
 * 本番MPUの読み方の模擬は、主としてFSP側バスウェイト設定で行い、
 * ここは粗い上乗せ調整用。 */
uint16_t board_bus_read_word(void);

/* 読み取りペース（サイクル数、0＝最速）を設定／取得する。 */
void     board_set_pace_cycles(uint32_t cycles);
uint32_t board_get_pace_cycles(void);

/* ------------------------------------------------------------------ */
/* 対向機プロファイル（可変応答の試験条件。bus_master_ra8p.c が保持） */
/* RA8Pの応答を意図的に遅くし、模擬装置側の滞留・期限の振る舞いを   */
/* 観測するための設定。既設MPUの性能値ではない。                     */
/* ------------------------------------------------------------------ */
typedef struct
{
    uint32_t read_start_delay_us; /* FLAG検出→読み開始の注入遅延 */
    uint32_t hc_jitter_ms;        /* HC周期への±ジッタ（0＝無し） */
} rx_peer_profile_t;

void bus_peer_profile_set(const rx_peer_profile_t *p);
const rx_peer_profile_t * bus_peer_profile_get(void);

/* データ有無（READY_MODE で切替）。MODE 0 では常に true。 */
bool board_data_ready(void);

/* データが来るまでブロックして待つ。timeout_ms 以内にデータが
 * 有れば true、無ければ false を返す（呼び手は有効フラグ等の
 * 再確認に使う。通常の起床であってエラーではない）。
 * 待ち方は READY_MODE で変わるが、いずれもタスクを寝かせる
 * （フラグを回して見ることはしない）：
 *   MODE 0：常時データ有りとして即時に true。
 *   MODE 1：FLAG を見て、無ければ 1 tick 寝てから見直す。
 *   MODE 2：IRQ2 コールバックからのタスク通知で起きる。
 *           待ち手は bus_reader スレッド開始時に
 *           board_set_reader_task() で自タスクを登録すること。 */
bool board_wait_data_ready(uint32_t timeout_ms);

/* MODE 2 の通知先（読取スレッド）の登録。void* は TaskHandle_t。 */
void board_set_reader_task(void * task_handle);

/* 読了後のFLAGクリア（P-24）。MODE 0/2 では内部状態の更新のみ、
 * MODE 1 では TODO(P-13) の位置へクリアを書く。 */
void board_data_clear(void);

/* ------------------------------------------------------------------ */
/* 割込みカウンタ（IRQ0セクタ／IRQ2リプライ）                          */
/* ------------------------------------------------------------------ */

uint32_t board_sector_count(void);    /* IRQ0受信数（R-03） */
uint32_t board_reply_irq_count(void); /* IRQ2受信数（参考） */

/* ------------------------------------------------------------------ */
/* ヘルスチェック（対抗側→シミュレーター、R-02）                      */
/* ------------------------------------------------------------------ */

/* 要求をアサートし、応答が返るまで待つ。
 * 応答があれば true を返し *elapsed_cycles に要求→応答のサイクル数を返す。
 * timeout_cycles を過ぎたら要求を戻して false を返す。
 * 計測はDWTサイクルカウンタ（ボード層に隔離）。 */
bool board_hc_transact(uint32_t timeout_cycles, uint32_t * elapsed_cycles);

/* サイクルカウンタと単位換算 */
uint32_t board_cycle_now(void);
uint32_t board_us_to_cycles(uint32_t us);
uint32_t board_cycles_to_us(uint32_t cycles);

/* ------------------------------------------------------------------ */
/* 報告用UDP（FreeRTOS+TCP）                                           */
/* ------------------------------------------------------------------ */

/* IPリンクアップ後に1回呼ぶ。ソケットを開ければ true。 */
bool board_udp_open(void);

/* 報告テキストを BUSMOCK_RX_REPORT_IP:PORT へ送る。 */
bool board_udp_send(const void * data, uint32_t len);

/* ------------------------------------------------------------------ */
/* キャプチャリングバッファ（内蔵RAM配置、デバッグ用）                 */
/* ------------------------------------------------------------------ */

/* 直近メッセージを内蔵RAMのリングへ残す（異常時の事後確認用）。 */
void     board_capture_push(const uint16_t msg[BUSMOCK_MSG_WORDS]);
uint32_t board_capture_count(void);
/* back=0 が最新。範囲外なら false。 */
bool     board_capture_peek(uint32_t back, uint16_t msg_out[BUSMOCK_MSG_WORDS]);

#endif /* BOARD_RA8P_H */
