/*
 * FreeRTOS.h -- PCスタブ対向 (ホスト結合) 用の最小 FreeRTOS シム。
 *
 * 実機の FreeRTOS とは実行環境が異なる。対象は rx_stub.c が使う
 * API のみ (タスク生成、タスク通知、遅延)。ティックは 1 ms とする
 * (実機 bussim_sim の configTICK_RATE_HZ=1000 と同じ換算)。
 * タスク通知は実セマンティクスで実装する (test/rtos_shim の
 * ulTaskNotifyTake は睡眠で代用しており通知を実装していないため、
 * 本ディレクトリで別途用意する)。
 */
#ifndef HOST_INTEROP_FREERTOS_H
#define HOST_INTEROP_FREERTOS_H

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
#define portMAX_DELAY ((TickType_t) 0xFFFFFFFFu)

/* ホストシムの tick は 1 ms (pdMS_TO_TICKS は恒等) */
#define pdMS_TO_TICKS(ms) ((TickType_t) (ms))

#endif /* HOST_INTEROP_FREERTOS_H */
