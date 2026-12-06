/*
* bus_slave_ra8d.c -- AP-RA8D-0A シミュレーター側（FPGA役）エントリ
*
* 目的（2026-11-09訂正）：既設MPUの処理上限を実測するシミュレーター。
* リプライデータ（7語/件）を隙間なしで最速で送り込み、DUTの吞み込み
* 限界を測る。機数換算は m（parameters.md P-15）で後から行う。
* 自宅ベンチでは対抗側はRA8P（本番MPUの代役）。本番の相手は
* 既設RA8D（リプライ処理ユニットMPU・実ファーム）。
*
* 本ファイルはエントリ（初期化の結線）だけを担う。実装は分割した：
* - busmock_core.c/.h: プロトコル処理・パラメータ・供給管理
* （ハード非依存。gccで構文・動作確認済み）
* - busmock_crc.c/.h: CRC-16/CCITT（PCアプリと同一方式）
* - bus_board_ra8d.c: FSP依存部（GPIO提示、GPTセクタ波形、
* ヘルスチェック割込み、UDP、両スレッド）
* - busmock_board.h: 上記の境界
* 共有パラメータ定義は../busmock_params.h（includeパスに親フォルダ
* を加えること）。仕様の正本は parameters.md（P-01〜P-34）、
* プロトコルは protocol.md v0.3、バス側形式は packet-definition.md。
*
* 使い方（サンプルプロジェクトへの組み込み）：
* etherサンプル（FreeRTOS+TCP）を土台に、本フォルダの.c/.h を
* 追加し、bus_board_ra8d.c 冒頭に列挙した FSP 設定（供給スレッド
* 追加、GPT g_timer0、外部割込み g_external_irq_hc、ピン設定、
* SDRAMセクション）を行い、hal_entry から bus_mock_sender_init()
* を1回呼ぶ。net スレッドはサンプルのものを本ファイル群の
* net_thread_entry に置き換える。
*
* （詳細は各ファイル冒頭と TODO(P-xx) 参照）
* - P-07 IRQ極性（仮置き：負論理）
* - P-13 FLAG位置（仮置き：IRQ2線をフラグ兼用、読了で自側が落とす）
* - P-14 読取アドレス（仮置き：0、下位14ビット照合）
* - P-16/P-21 GPT源クロック絶対値とTPCS（仮置き：120 MHz、/1）
* - P-17/P-19/P-20 波形値（仮置き：パルス幅＝周期の1/10、
* HC応答パルス10 µs、HC期限超過の実測は入力キャプチャ待ち）
* - P-18 RESP_DELAYの単位解釈（仮置き：CPUサイクル）
* - P-25 パラメータ一括864バイトの内部レイアウト（仮置きレイアウト
* を busmock_core.c に実装。本番資料で確定したら差し替える）
* - FSP設定一式（スレッド／GPT／外部割込み／ピン／リンカ）は
* bus_board_ra8d.c 冒頭のリストが正本
* - この環境（FSPなし）ではボード層のビルド確認は未実施
*/

#include <stdint.h>

#include "busmock_core.h"
#include "busmock_board.h"

/* エントリ：hal_entry（FSP生成コード）から1回だけ呼ぶ。
* 順序：バッファ取得 → コア初期化（パラメータ既定値が入る） →
* ボード初期化（SDRAM初期化と波形の初期反映がパラメータを読む）。 */
void bus_mock_sender_init(void)
{
uint32_t words = 0u;
uint16_t * p_buf = bus_board_buffer(&words);

busmock_core_init(p_buf, words, bus_board_transport_write);
bus_board_init();
}
