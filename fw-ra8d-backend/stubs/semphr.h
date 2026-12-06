/* スタブ（構文確認用）：実機では FSP 同梱の FreeRTOS のものを使う */
#ifndef SEMPHR_STUB_H
#define SEMPHR_STUB_H
#include "FreeRTOS.h"
typedef struct { uint32_t dummy; } StaticSemaphore_t;
typedef StaticSemaphore_t * SemaphoreHandle_t;
#define portMAX_DELAY 0xFFFFFFFFu
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t * buf);
BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t h);
#endif
