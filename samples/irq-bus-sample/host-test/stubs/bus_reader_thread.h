/* Host-test stand-in for the FSP-generated bus_reader_thread.h
 * (the generated header is part of the bench project and is not
 * in this repository). It only needs to declare the entry point
 * and pull in the RTOS types the .c file uses. */
#ifndef HOSTTEST_BUS_READER_THREAD_H
#define HOSTTEST_BUS_READER_THREAD_H

#include "FreeRTOS.h"
#include "task.h"

void bus_reader_thread_entry(void * pvParameters);

#endif
