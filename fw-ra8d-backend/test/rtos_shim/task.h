#ifndef TASK_SHIM_H
#define TASK_SHIM_H
#include "FreeRTOS.h"
typedef void * TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
typedef struct { uint32_t dummy; } StaticTask_t;
typedef uint32_t StackType_t;
TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char * name,
                               uint32_t stack_words, void * param,
                               UBaseType_t prio, StackType_t * stack,
                               StaticTask_t * tcb);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks);
void xTaskNotifyGive(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t h);
#endif
