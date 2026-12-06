/* queue.h -- ホスト試験用シム（freertos_shim.c が実装） */
#ifndef HOST_SHIM_QUEUE_H
#define HOST_SHIM_QUEUE_H

#include "FreeRTOS.h"

typedef struct shim_queue * QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size);
BaseType_t    xQueueSend(QueueHandle_t queue, const void * item, TickType_t wait_ticks);
BaseType_t    xQueueReceive(QueueHandle_t queue, void * item, TickType_t wait_ticks);

#endif /* HOST_SHIM_QUEUE_H */
