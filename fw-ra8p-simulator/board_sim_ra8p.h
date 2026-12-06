/*
 * board_sim_ra8p.h -- シミュレーター（RA8P、FPGA役）ボード層インターフェース
 *
 * 役割反転（2026-12-04、ユーザ指示）：RA8P がバス提示側（FPGA役）、
 * RA8D が受信側（対抗側・デバッグ対象）。本ファイルは RA8P 側の
 * ハード依存（GPIO によるデータ駆動、RD 線の読み、DWT、UDP）を隔離する。
 *
 * 提示方式は RA8D バックエンド（fw-ra8d-backend/backend_ra8d.c）の
 * 従動供給と同じ規律：
 *   - RD はアクティブロー。語は先行して駆動しておく（プリドライブ）。
 *   - 相手が RD を解除したエッジ（立上り）で「1語読まれた」と数え、
 *     次の語を駆動する。データは RD アサート中ずっと安定させる。
 *   - 受信側（READY_MODE=0、常時ポーリングで固定アドレスを読む）の
 *     読みサイクルが RD を作る。本層は RD のレベルを読むだけ。
 *
 * ピン割当（根拠：本プロジェクトの configuration.xml の configSetting。
 * 受信側プロジェクト bussim_ra8p_receiver と同一基板・同一配線）：
 *   データ D0..D15 ＝ SDRAM と共用の DQ0..DQ15 ピン
 *     DQ0=P302, DQ1=P301, DQ2=P300, DQ3=P112, DQ4=P113, DQ5=P114,
 *     DQ6=P115, DQ7=P609, DQ8=PA11, DQ9=PA12, DQ10=PA13, DQ11=PA14,
 *     DQ12=P610, DQ13=P611, DQ14=P612, DQ15=P613
 *   RD = PA07（受信側プロジェクトでは bus.rd として出力に設定されて
 *     いた線。本プロジェクトでは GPIO 入力として読む）
 *   データピンは pin_data.c で GPIO 出力（初期 Low）に変更済み。
 *   PA07 は pin_data.c から外し、リセット状態（GPIO 入力）のまま使う。
 *   CS0（CSC）はマスタとして初期化しない。SDRAM は不使用
 *   （BSP_CFG_SDRAM_ENABLED=0、受信側プロジェクトと同じ）。
 *
 * ポート対応（drive_word のビット配置）：
 *   PORT3  bit2=D0, bit1=D1, bit0=D2
 *   PORT1  bit12=D3, bit13=D4, bit14=D5, bit15=D6
 *   PORT6  bit9=D7, bit10=D12, bit11=D13, bit12=D14, bit13=D15
 *   PORT10 bit11=D8, bit12=D9, bit13=D10, bit14=D11
 */
#ifndef BOARD_SIM_RA8P_H
#define BOARD_SIM_RA8P_H

#include <stdint.h>
#include <stdbool.h>

/* 報告先（受信側プロジェクトと同じ PC アプリ受け口） */
#define BUSMOCK_TX_REPORT_IP      "192.168.1.100"
#define BUSMOCK_TX_REPORT_PORT    (50011u)

/* TODO: コンフィギュレータのクロック設定に一致させること。
 * 受信側プロジェクトと同じ前提（CPUCLK 1 GHz）。 */
#define BUSMOCK_TX_CPU_HZ         (1000000000u)

/* 初期化（R_BSP_WarmStart の POST_C から1回。ピン設定適用後）。
 * DWT サイクルカウンタを開始し、アイドル語（0x0000）を駆動する。
 * CSC／SDRAM には触れない。 */
void sim_board_init(void);

/* 1語をデータピンへ駆動する（4ポートの PODR をビット配置どおり書く）。 */
void sim_drive_word(uint16_t word);

/* アイドル語。種別ニブル 0 は受信側の組立器が再同期で捨てる値
 * （recv_core.c の rx_asm_feed_word：種別 0 はスロット未設定）。
 * メッセージ間ギャップと起動直後はこれを駆動する。 */
#define SIM_IDLE_WORD             (0x0000u)

/* RD 線の現在レベル。true = アサート中（物理 Low、アクティブロー）。 */
bool sim_rd_asserted(void);

/* DWT サイクルカウンタと単位換算（受信側 board_ra8p.c と同じ実装） */
uint32_t sim_cycle_now(void);
uint32_t sim_us_to_cycles(uint32_t us);

/* 報告用UDP（FreeRTOS+TCP）。受信側 board_ra8p.c と同じ経路。 */
bool sim_udp_open(void);
bool sim_udp_send(const void * data, uint32_t len);

#endif /* BOARD_SIM_RA8P_H */
