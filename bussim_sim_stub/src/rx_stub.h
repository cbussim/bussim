/*
 * rx_stub.h -- RA8P レシーバの RA8D 内スタブ（BUSSIM_RX_STUB 用）
 *
 * 対抗側（RA8P）と別 PC のデバッグ環境が用意できるまでの間、
 * RA8P のプログラムの一部（検証コア recv_core）を RA8D 内の
 * 別スレッドで動かし、バス I/O（データピンの現在値の読み）
 * 経由で提示を取り込む。RA8D 側（提示・バス駆動）は実機
 * そのもので、受信側だけを代行する形になる。
 * 照合相手は backend_ra8d_status の提示カウンタ
 * （presents_started／words_served／presents_completed）。
 * 実対抗が RD を駆動する構成では有効化しないこと。
 */
#ifndef RX_STUB_H
#define RX_STUB_H

#include "../fw-ra8p-receiver/recv_core.h"

extern rx_core_t  g_rx_stub_core;    /* スタブの検証コア状態 */
extern rx_stats_t g_rx_stub_stats;   /* 集計スナップショット（words_read 込み） */
extern volatile uint32_t g_rx_stub_taken; /* バスから取り込んだ語数 */

/* 有効／無効フラグ（デバッガから 1／0 を書く）。
 * 既定は 0＝無効：スタブはバスへ一切触れず、提示は現在の語で待つ。
 * 使うときは、デバッガで止めて 1 を書いてから再開する。
 * 0 に戻せば、その場で取り込みをやめる（切り分け用）。 */
extern volatile uint32_t g_rx_stub_enable;

void rx_stub_create(void);

#endif /* RX_STUB_H */
