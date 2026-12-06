/* ホスト結合試験用の最小 FreeRTOS シム（POSIX スレッド実装）。
 * 実機の FreeRTOS とは実行環境が異なる。対象は sim_app.c が
 * 使う API のみ。ティックはホスト試験の都合で 100 µs とする
 * （実機の 1 ms とは異なることを試験条件として明記する）。 */
#ifndef FREERTOS_SHIM_H
#define FREERTOS_SHIM_H
#include <stdint.h>
#include <stddef.h>
typedef uint32_t TickType_t;
typedef long     BaseType_t;
typedef unsigned long UBaseType_t;
#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdFAIL  0
#define configMAX_PRIORITIES 8
#endif
