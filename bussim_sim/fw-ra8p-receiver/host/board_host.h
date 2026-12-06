/*
 * board_host.h -- ホスト試験用ボード層の試験操作・計測 API
 *
 * board_host.c が board_ra8p.h を実装する。こちらは試験側が
 * 語列を流し込み、ボード層の呼出し回数と UDP 報告を取り出す
 * ための追加 API。
 */
#ifndef BOARD_HOST_H
#define BOARD_HOST_H

#include <stdint.h>

#include "busmock_params.h" /* BUSMOCK_MSG_WORDS */

/* 試験入力：語／メッセージを提示側 FIFO へ入れる */
void host_push_word(uint16_t word);
void host_push_msg(const uint16_t msg[BUSMOCK_MSG_WORDS]);

/* 計測：ボード層の呼出し回数（待ちがブロックしているかの証拠） */
uint32_t host_wait_calls(void);
uint32_t host_read_calls(void);

/* UDP 報告の捕捉 */
uint32_t    host_udp_count(void);
const char * host_udp_last(void);

#endif /* BOARD_HOST_H */
