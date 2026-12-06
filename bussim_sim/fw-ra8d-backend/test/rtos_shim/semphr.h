#ifndef SEMPHR_SHIM_H
#define SEMPHR_SHIM_H
#include "FreeRTOS.h"
#include <pthread.h>
typedef struct { pthread_mutex_t m; } StaticSemaphore_t;
typedef StaticSemaphore_t * SemaphoreHandle_t;
#define portMAX_DELAY 0xFFFFFFFFu
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t * buf);
BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t h);
#endif
