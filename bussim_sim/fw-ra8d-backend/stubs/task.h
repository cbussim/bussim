/* ホスト構文確認専用のスタブ */
#ifndef STUB_TASK_H
#define STUB_TASK_H

#include "FreeRTOS.h"

TaskHandle_t xTaskCreateStatic(void (*pxTaskCode)(void *), const char *pcName,
                               uint32_t ulStackDepth, void *pvParameters,
                               UBaseType_t uxPriority, StackType_t *puxStackBuffer,
                               StaticTask_t *pxTaskBuffer);
uint32_t ulTaskNotifyTake(BaseType_t xClearCountOnExit, uint32_t xTicksToWait);
void vTaskNotifyGiveFromISR(TaskHandle_t xTaskToNotify, BaseType_t *pxHigherPriorityTaskWoken);
void vTaskDelay(uint32_t xTicksToDelay);
void vTaskDelayUntil(TickType_t *pxPreviousWakeTime, uint32_t xTimeIncrement);
TickType_t xTaskGetTickCount(void);

#endif
