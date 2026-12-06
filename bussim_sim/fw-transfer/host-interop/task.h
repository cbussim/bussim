/*
 * task.h -- PCスタブ対向 (ホスト結合) 用の task API シム宣言。
 * 実装は host_rtos_shim.c (POSIX スレッド、タスク通知は実セマンティクス)。
 */
#ifndef HOST_INTEROP_TASK_H
#define HOST_INTEROP_TASK_H

#include "FreeRTOS.h"
#include <sched.h>

typedef void * TaskHandle_t;
typedef void (* TaskFunction_t)(void *);
typedef uint32_t StackType_t;
/* 静的 TCB の置き場。中身はシムが使わない (ハンドルは別途確保する) */
typedef struct { uint64_t _blob[16]; } StaticTask_t;

TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char * name,
                               uint32_t stack_words, void * param,
                               UBaseType_t prio, StackType_t * stack,
                               StaticTask_t * tcb);
uint32_t ulTaskNotifyTake(BaseType_t clear_count_on_exit, TickType_t ticks);
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t * higher_prio_woken);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t h);

#define taskYIELD() sched_yield()
#define portYIELD_FROM_ISR(x) ((void) (x))

#endif /* HOST_INTEROP_TASK_H */
