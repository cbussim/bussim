/* ホスト試験用スタブ（test_shim_net_state.c 専用） */
#ifndef INC_TASK_H
#define INC_TASK_H
#include "FreeRTOS.h"
typedef void * TaskHandle_t;
typedef void (* TaskFunction_t)(void *);
BaseType_t xTaskCreate(TaskFunction_t fn, const char * name,
                       uint32_t stack_words, void * param,
                       UBaseType_t prio, TaskHandle_t * handle);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t h);
TickType_t xTaskGetTickCount(void);
#endif
