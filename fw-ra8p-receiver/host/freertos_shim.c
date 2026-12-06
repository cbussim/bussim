/*
 * freertos_shim.c -- ホスト試験用 FreeRTOS シムの実装（pthread）
 *
 * tick = 単調時計のミリ秒（1000 Hz 前提）。タスクは pthread、
 * ディレイは nanosleep、キューは mutex＋条件変数のリング。
 */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>

/* ------------------------------------------------------------------ */
/* 時刻                                                                */
/* ------------------------------------------------------------------ */

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000u + (uint64_t) (ts.tv_nsec / 1000000L);
}

static void sleep_ms(uint32_t ms)
{
    struct timespec ts;
    ts.tv_sec  = (time_t) (ms / 1000u);
    ts.tv_nsec = (long) (ms % 1000u) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
    {
    }
}

TickType_t xTaskGetTickCount(void)
{
    static uint64_t base = 0u;
    if (base == 0u)
    {
        base = now_ms();
    }
    return (TickType_t) (now_ms() - base);
}

/* ------------------------------------------------------------------ */
/* タスク                                                              */
/* ------------------------------------------------------------------ */

struct shim_task
{
    pthread_t       th;
    TaskFunction_t  fn;
    void *          params;
};

static __thread struct shim_task * s_current = NULL;

static void * task_trampoline(void * arg)
{
    struct shim_task * t = (struct shim_task *) arg;
    s_current = t;
    t->fn(t->params);
    return NULL;
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char * name,
                       uint32_t stack_depth, void * params,
                       UBaseType_t priority, TaskHandle_t * out_handle)
{
    struct shim_task * t = (struct shim_task *) calloc(1u, sizeof *t);
    (void) name;
    (void) stack_depth;
    (void) priority;
    if (t == NULL)
    {
        return pdFAIL;
    }
    t->fn     = fn;
    t->params = params;
    if (pthread_create(&t->th, NULL, task_trampoline, t) != 0)
    {
        free(t);
        return pdFAIL;
    }
    if (out_handle != NULL)
    {
        *out_handle = t;
    }
    return pdPASS;
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    return s_current;
}

void vTaskDelay(TickType_t ticks)
{
    if (ticks == portMAX_DELAY)
    {
        for (;;)
        {
            sleep_ms(60000u);
        }
    }
    if (ticks > 0u)
    {
        sleep_ms(ticks);
    }
}

void vTaskDelayUntil(TickType_t * last_wake, TickType_t increment)
{
    TickType_t target = *last_wake + increment;
    TickType_t now    = xTaskGetTickCount();
    *last_wake = target;
    if ((int32_t) (target - now) > 0)
    {
        sleep_ms((uint32_t) (target - now));
    }
}

void shim_task_yield(void)
{
    sched_yield();
}

/* ------------------------------------------------------------------ */
/* キュー                                                              */
/* ------------------------------------------------------------------ */

struct shim_queue
{
    pthread_mutex_t mu;
    pthread_cond_t  not_empty;
    uint8_t *       buf;
    UBaseType_t     length;
    UBaseType_t     item_size;
    UBaseType_t     head;
    UBaseType_t     count;
};

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    struct shim_queue * q = (struct shim_queue *) calloc(1u, sizeof *q);
    if (q == NULL)
    {
        return NULL;
    }
    q->buf = (uint8_t *) calloc(length, item_size);
    if (q->buf == NULL)
    {
        free(q);
        return NULL;
    }
    pthread_mutex_init(&q->mu, NULL);
    pthread_cond_init(&q->not_empty, NULL);
    q->length    = length;
    q->item_size = item_size;
    return q;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void * item, TickType_t wait_ticks)
{
    struct shim_queue * q = queue;
    (void) wait_ticks; /* 本シムの送信は常にノンブロッキング（呼び手も 0 指定） */
    pthread_mutex_lock(&q->mu);
    if (q->count >= q->length)
    {
        pthread_mutex_unlock(&q->mu);
        return pdFAIL;
    }
    memcpy(q->buf + ((q->head + q->count) % q->length) * q->item_size,
           item, q->item_size);
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->mu);
    return pdPASS;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void * item, TickType_t wait_ticks)
{
    struct shim_queue * q = queue;
    BaseType_t ok = pdPASS;

    pthread_mutex_lock(&q->mu);
    if (q->count == 0u)
    {
        if (wait_ticks == 0u)
        {
            pthread_mutex_unlock(&q->mu);
            return pdFAIL;
        }
        if (wait_ticks == portMAX_DELAY)
        {
            while (q->count == 0u)
            {
                pthread_cond_wait(&q->not_empty, &q->mu);
            }
        }
        else
        {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_sec  += (time_t) (wait_ticks / 1000u);
            ts.tv_nsec += (long) (wait_ticks % 1000u) * 1000000L;
            if (ts.tv_nsec >= 1000000000L)
            {
                ts.tv_sec++;
                ts.tv_nsec -= 1000000000L;
            }
            while (q->count == 0u)
            {
                if (pthread_cond_timedwait(&q->not_empty, &q->mu, &ts) == ETIMEDOUT)
                {
                    break;
                }
            }
        }
    }
    if (q->count == 0u)
    {
        ok = pdFAIL;
    }
    else
    {
        memcpy(item, q->buf + q->head * q->item_size, q->item_size);
        q->head = (q->head + 1u) % q->length;
        q->count--;
    }
    pthread_mutex_unlock(&q->mu);
    return ok;
}
