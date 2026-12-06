/*
 * FreeRTOS.h -- ホスト試験用シム（実物ではない）
 *
 * bus_master_ra8p.c のスレッド構成をホストで単体試験するための
 * 最小限の FreeRTOS API 模擬。pthread で実装する（freertos_shim.c）。
 * tick は 1000 Hz 前提（pdMS_TO_TICKS は恒等）。優先度は保持するが
 * ホストのスケジューリングは OS 任せのため、単核での飢えの再現は
 * しない。飢えの有無は「待ちがブロックしているか」をボード層の
 * 呼出し回数で判定する（test_bus_master.c 参照）。
 */
#ifndef HOST_SHIM_FREERTOS_H
#define HOST_SHIM_FREERTOS_H

#include <stdint.h>
#include <stddef.h>

typedef uint32_t TickType_t;
typedef long     BaseType_t;
typedef unsigned long UBaseType_t;

#define pdTRUE        (1)
#define pdFALSE       (0)
#define pdPASS        (1)
#define pdFAIL        (0)
#define portMAX_DELAY ((TickType_t) 0xFFFFFFFFu)
#define pdMS_TO_TICKS(x) ((TickType_t) (x))

#endif /* HOST_SHIM_FREERTOS_H */
