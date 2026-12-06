/* task.h -- ホスト試験用シム（freertos_shim.c が実装） */
#ifndef HOST_SHIM_TASK_H
#define HOST_SHIM_TASK_H

#include "FreeRTOS.h"

typedef void (* TaskFunction_t)(void *);
typedef struct shim_task * TaskHandle_t;

BaseType_t   xTaskCreate(TaskFunction_t fn, const char * name,
                         uint32_t stack_depth, void * params,
                         UBaseType_t priority, TaskHandle_t * out_handle);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
UBaseType_t  ulTaskNotifyTake(BaseType_t clear_count_on_exit, TickType_t wait_ticks);
void         vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t * higher_priority_task_woken);
#define portYIELD_FROM_ISR(x) do { (void) (x); } while (0)
void         vTaskDelay(TickType_t ticks);
void         vTaskDelayUntil(TickType_t * last_wake, TickType_t increment);
TickType_t   xTaskGetTickCount(void);
void         shim_task_yield(void);
#define taskYIELD() shim_task_yield()

#endif /* HOST_SHIM_TASK_H */
