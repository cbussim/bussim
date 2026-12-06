/* ホスト試験用スタブ（test_shim_net_state.c 専用）。
 * 実 FreeRTOS+TCP ヘッダの代替であり、対象は ra8d_udp_shim.c が
 * 使う最小限の型・定数だけ。ティックは 1 ms とする（試験条件）。 */
#ifndef INC_FREERTOS_H
#define INC_FREERTOS_H
#include <stdint.h>
#include <stddef.h>
typedef uint32_t TickType_t;
typedef long     BaseType_t;
typedef unsigned long UBaseType_t;
#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdFAIL  0
#define configTICK_RATE_HZ 1000
#define pdMS_TO_TICKS(ms) ((TickType_t) (ms))
#endif
