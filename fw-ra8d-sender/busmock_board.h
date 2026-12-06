/*
 * busmock_board.h - ボード層（FSP依存）のインタフェース
 *
 * busmock_core（ハード非依存）と FSP 実装（bus_board_ra8d.c）の境界。
 * エントリ（bus_slave_ra8d.c）は本ヘッダ越しにボード層を使う。
 *
 * スレッド構成（design.md §4、FSP の configuration.xml で定義する）：
 *   - net スレッド（T-01/T-03）：FreeRTOS+TCP 初期化、UDP受信→コア、
 *     セクタティックの受け渡し、コアの周期処理、波形パラメータ反映
 *   - 供給スレッド（T-02）：RD監視と語の先行提示、IRQ2駆動
 *   - ヘルスチェック応答（I-01）：割込み経路。タスクでは作らない
 * FreeRTOS の優先度は数が大きいほど高い（μITRON／VxWorks と逆）。
 * 供給スレッド > net スレッド の順で高くする。
 */
#ifndef BUSMOCK_BOARD_H
#define BUSMOCK_BOARD_H

#include <stdint.h>

/* ボード初期化：SDRAM初期化、GPIO初期レベル、DWT有効化、
 * GPT（セクタ波形）とヘルスチェック割込みの開始。
 * 波形の初期反映でコアのパラメータを読むため、busmock_core_init()
 * の後に呼ぶこと（エントリ bus_slave_ra8d.c の順序を参照）。 */
void bus_board_init(void);

/* 蓄積バッファ（SDRAM配置）の先頭と容量（語数）を返す。 */
uint16_t * bus_board_buffer(uint32_t * p_words_out);

/* フレーム送信（コアの tx コールバックとして渡す）。
 * 実体は UDP：直近に受信した相手（PC）へ送る。相手未確定なら捨てる。
 * net スレッド文脈からのみ呼ばれる前提（コア側の約束による）。 */
void bus_board_transport_write(const uint8_t * p_data, uint32_t length);

/* GPTセクタ割込みが溜めたティック数を、読み取ってクリアする。
 * net スレッドが周期的に呼び、回数分だけ busmock_core_on_sector_tick()
 * を呼ぶ。 */
uint32_t bus_board_sector_take_ticks(void);

/* 波形パラメータ（セクタ周期・パルス幅）をGPTへ反映する。
 * 前回反映値と異なるときだけ触る。net スレッドから呼ぶ。 */
void bus_board_apply_waveform_params(void);

/* FSPスレッドエントリ（configuration.xml のスレッド定義と対応させる） */
void net_thread_entry(void * pvParameters);   /* etherサンプル由来の net スレッド */
void serve_thread_entry(void * pvParameters); /* 新規追加する供給スレッド */

#endif /* BUSMOCK_BOARD_H */
