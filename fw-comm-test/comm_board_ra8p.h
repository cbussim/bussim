/*
 * comm_board_ra8p.h -- 通信テスト（RA8P・MPU役）ボード層インターフェース
 *
 * FSP／FreeRTOS+TCPに触る部分はすべて comm_board_ra8p.c に隔離し、
 * 上位（comm_test_ra8p.c）はこのヘッダだけを見る。書き方は対抗側本体の
 * board_ra8p.h/.c（fw-ra8p-receiver）に合わせた。
 * 土台は AN2018 ether_sample_ch0（FSP V6.2.0、FreeRTOS+TCP、tick 1000 Hz）。
 *
 * ボード固有の前提：
 *   - 自局IPはサンプル ch0 の 192.168.1.200 のままだと RA8D側と衝突
 *     するため 192.168.1.201 に変更する（プロジェクト側のIP設定）。
 *     MAC読みのチャネルは ch0 のまま。
 *   - IRQ0（セクタ）＝P400（CN2.11）。対抗側本体の g_sector_irq と
 *     同じ割付を想定する（コンフィギュレータ側の設定は comm_test_ra8p.c
 *     冒頭コメント参照）。
 */
#ifndef COMM_BOARD_RA8P_H
#define COMM_BOARD_RA8P_H

#include <stdint.h>
#include <stdbool.h>

#include "busmock_params.h"   /* BUSMOCK_MSG_WORDS */
#include "comm_test_core.h"   /* comm_bus_msg_t 等 */

/* ------------------------------------------------------------------ */
/* 仮置き・TODO（本番資料／ベンチ計画で確定させる）                    */
/* ------------------------------------------------------------------ */

/* TODO(P-14): 読出／書出アドレスが乗るCS領域のベース。対抗側本体と
 * 同じく CS0=0x80000000 を仮置き。FSPのバス／CS設定に合わせること。 */
#define COMM_TEST_CS_BASE        (0x80000000u)

/* TODO(P-14): 読出口は固定アドレス（FIFO口を想定し、同じアドレスを
 * 7回読むと7ワードが順に出てくる形）。実アドレスは未確認。 */
#define COMM_TEST_BUS_RD_ADDR    (COMM_TEST_CS_BASE + 0x0000u)

/* TODO(P-14): 書出口も固定アドレス仮置き。読出口と同一か別かも含め
 * 未確認（FPGA側の仕様が確定したら差し替える）。 */
#define COMM_TEST_BUS_WR_ADDR    (COMM_TEST_CS_BASE + 0x0200u)

/* TODO: ベンチのLAN計画に合わせる。サーバ＝PC側テストサーバ。
 * （RA8P自身は .201 を使うので、サンプル約束の PC=.201 は使えない） */
#define COMM_TEST_SERVER_IP      "192.168.1.100"
#define COMM_TEST_UDP_PORT       (50021u)  /* 送受信で同じポートを使う */

/* ------------------------------------------------------------------ */
/* 初期化                                                              */
/* ------------------------------------------------------------------ */

/* IRQ0（g_sector_irq）の open／enable。コールバック登録自体は
 * configuration.xml 側（comm_test_ra8p.c の comm_test_irq0_callback
 * を Callback に指定）。FSP生成インスタンスが前提。 */
void comm_board_init(void);

/* ------------------------------------------------------------------ */
/* バス読み書き（固定アドレス×7回。1メッセージ分）                     */
/* ------------------------------------------------------------------ */

/* 読出口から7ワード取り込む（IRQ0コールバック内から呼ぶ想定） */
void comm_board_bus_read7(uint16_t words_out[BUSMOCK_MSG_WORDS]);

/* 書出口へ7ワード書き出す（IRQ0コールバック内から呼ぶ想定） */
void comm_board_bus_write7(const uint16_t words[BUSMOCK_MSG_WORDS]);

/* ------------------------------------------------------------------ */
/* UDP（FreeRTOS+TCP。サーバ＝PCとの送受信）                           */
/* ------------------------------------------------------------------ */

/* IPリンクアップ後に1回呼ぶ。送信用／受信用ソケットを開き、
 * 受信用は COMM_TEST_UDP_PORT で bind する。あわせてパケット定義
 * 受信用ソケット（COMM_PKT_DEF_UDP_PORT = 50022）を開く。
 * 開ければ true。 */
bool comm_board_udp_open(void);

/* サーバ（COMM_TEST_SERVER_IP:COMM_TEST_UDP_PORT）へ送る */
bool comm_board_udp_send(const void * p_data, uint32_t len);

/* サーバからの受信。戻り値：>0＝受信バイト数、0＝タイムアウト
 * （内部で短い受信タイムアウトを設定済み）、<0＝ソケット異常 */
int32_t comm_board_udp_recv(uint8_t * p_buf, uint32_t cap);

/* パケット定義データグラムの受信（PCから不特定アドレスで受ける）。
 * 戻り値の約束は comm_board_udp_recv と同じ。内部タイムアウトは
 * 1 tick と短く、受信タスクのついでに覗く使い方を想定する。 */
int32_t comm_board_pktdef_recv(uint8_t * p_buf, uint32_t cap);

#endif /* COMM_BOARD_RA8P_H */
