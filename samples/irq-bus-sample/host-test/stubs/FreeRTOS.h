/* Host-test FreeRTOS stub (virtual time). Minimal types only;
 * the scheduler lives in rtos_shim_vt.c. Following the pattern of
 * fw-ra8d-backend/test/rtos_shim, but with a virtual 1 ms tick
 * instead of host real time. */
#ifndef HOSTTEST_FREERTOS_H
#define HOSTTEST_FREERTOS_H

#include <stdint.h>
#include <stddef.h>

typedef uint32_t TickType_t;
typedef long     BaseType_t;
typedef unsigned long UBaseType_t;

#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdFAIL  0

#endif
