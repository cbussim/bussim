/* Host-test task stub (virtual time). Tick length is a per-TU
 * compile-time constant so the two boards can be given slightly
 * different tick rates (independent crystals on real hardware):
 * pass -DHARNESS_TICK_US=999 for a 0.1% fast slave tick, etc.
 * The runtime wake math in rtos_shim_vt.c uses the tick length
 * handed to the task at spawn time, which the build keeps equal
 * to HARNESS_TICK_US of the TU that runs in that task. */
#ifndef HOSTTEST_TASK_H
#define HOSTTEST_TASK_H

#include "FreeRTOS.h"

#ifndef HARNESS_TICK_US
#define HARNESS_TICK_US 1000
#endif

#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(x) ((TickType_t) (((x) * 1000U) / HARNESS_TICK_US))

void vTaskDelay(TickType_t ticks);
TickType_t xTaskGetTickCount(void);

/* Critical sections defer this side's IRQ deliveries, like the
 * real interrupt mask does (see hal_stub.c). */
void harness_critical_enter(void);
void harness_critical_exit(void);
#define taskENTER_CRITICAL() harness_critical_enter()
#define taskEXIT_CRITICAL()  harness_critical_exit()

#endif
