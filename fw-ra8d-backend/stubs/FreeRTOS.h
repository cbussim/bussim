/* ホスト構文確認専用のスタブ（実機では FreeRTOS 本物を使う） */
#ifndef STUB_FREERTOS_H
#define STUB_FREERTOS_H

#include <stdint.h>
#include <stddef.h>

typedef long BaseType_t;
typedef unsigned long UBaseType_t;
typedef uint32_t StackType_t;
typedef uint32_t TickType_t;
typedef void *TaskHandle_t;
#define pdMS_TO_TICKS(ms) ((TickType_t) (ms))
#define taskYIELD() ((void) 0)
typedef struct { int dummy; } StaticTask_t;
#define pdTRUE  1
#define pdFALSE 0
#define configMAX_PRIORITIES 32
#define portYIELD_FROM_ISR(x) ((void) (x))

#endif
