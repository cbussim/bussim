/*
 * host_rtos_shim.c -- PCスタブ対向 (ホスト結合) 用 FreeRTOS シム実装。
 *
 * POSIX スレッドでタスクを実装し、タスク通知は FreeRTOS の
 * セマンティクス (通知カウント、ulTaskNotifyTake のクリア/減算、
 * タイムアウト) で実装する。tick は 1 ms。
 */
#define _DEFAULT_SOURCE
#include "task.h"

#include <pthread.h>
#include <stdlib.h>
#include <time.h>
#include <errno.h>

typedef struct
{
    pthread_t       th;
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    uint32_t        notify_count;
    TaskFunction_t  fn;
    void          * param;
} host_task_t;

static __thread host_task_t * tls_task;

static void * tramp(void * p)
{
    host_task_t * t = (host_task_t *) p;
    tls_task = t;
    t->fn(t->param);
    return NULL;
}

TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char * name,
                               uint32_t stack_words, void * param,
                               UBaseType_t prio, StackType_t * stack,
                               StaticTask_t * tcb)
{
    (void) name; (void) stack_words; (void) prio; (void) stack; (void) tcb;
    host_task_t * t = (host_task_t *) calloc(1, sizeof(*t));
    if (NULL == t) return NULL;
    pthread_mutex_init(&t->mu, NULL);
    pthread_cond_init(&t->cv, NULL);
    t->fn = fn;
    t->param = param;
    if (pthread_create(&t->th, NULL, tramp, t) != 0)
    {
        free(t);
        return NULL;
    }
    return (TaskHandle_t) t;
}

uint32_t ulTaskNotifyTake(BaseType_t clear_count_on_exit, TickType_t ticks)
{
    host_task_t * t = tls_task;
    if (NULL == t) return 0;

    pthread_mutex_lock(&t->mu);
    if (0u == t->notify_count && ticks != 0u)
    {
        if (portMAX_DELAY == ticks)
        {
            while (0u == t->notify_count)
                pthread_cond_wait(&t->cv, &t->mu);
        }
        else
        {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec += (time_t) (ticks / 1000u);
            ts.tv_nsec += (long) (ticks % 1000u) * 1000000L;
            if (ts.tv_nsec >= 1000000000L)
            {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            while (0u == t->notify_count)
            {
                if (pthread_cond_timedwait(&t->cv, &t->mu, &ts) == ETIMEDOUT)
                    break;
            }
        }
    }
    uint32_t v = t->notify_count;
    if (v != 0u)
    {
        if (pdTRUE == clear_count_on_exit) t->notify_count = 0;
        else                               t->notify_count--;
    }
    pthread_mutex_unlock(&t->mu);
    return v;
}

void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t * higher_prio_woken)
{
    host_task_t * t = (host_task_t *) task;
    if (NULL == t) return;
    pthread_mutex_lock(&t->mu);
    t->notify_count++;
    pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&t->mu);
    if (NULL != higher_prio_woken) *higher_prio_woken = pdFALSE;
}

void vTaskDelay(TickType_t ticks)
{
    struct timespec ts;
    ts.tv_sec = (time_t) (ticks / 1000u);
    ts.tv_nsec = (long) (ticks % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
}

void vTaskDelete(TaskHandle_t h)
{
    (void) h;
    pthread_exit(NULL);
}
