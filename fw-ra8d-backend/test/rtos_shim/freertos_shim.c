#define _DEFAULT_SOURCE
#include "task.h"
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>
typedef struct { TaskFunction_t fn; void * param; } tramp_t;
static void * tramp(void * p) { tramp_t * t = (tramp_t *) p; t->fn(t->param); free(t); return NULL; }
TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char * name,
                               uint32_t stack_words, void * param,
                               UBaseType_t prio, StackType_t * stack,
                               StaticTask_t * tcb)
{
    (void) name; (void) stack_words; (void) prio; (void) stack; (void) tcb;
    tramp_t * t = (tramp_t *) malloc(sizeof(*t));
    if (!t) return NULL;
    t->fn = fn; t->param = param;
    pthread_t * th = (pthread_t *) malloc(sizeof(pthread_t));
    if (!th) { free(t); return NULL; }
    if (pthread_create(th, NULL, tramp, t) != 0) { free(t); free(th); return NULL; }
    return (TaskHandle_t) th;
}
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks)
{
    (void) clear; usleep((useconds_t) ticks * 100u); return 0;
}
void xTaskNotifyGive(TaskHandle_t task) { (void) task; }
void vTaskDelay(TickType_t ticks) { usleep((useconds_t) ticks * 100u); }
void vTaskDelete(TaskHandle_t h) { (void) h; pthread_exit(NULL); }

#include "semphr.h"
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t * buf)
{
    if (!buf) return NULL;
    pthread_mutex_init(&buf->m, NULL);
    return buf;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t h, TickType_t wait)
{
    (void) wait; if (!h) return pdFALSE;
    return pthread_mutex_lock(&h->m) == 0 ? pdTRUE : pdFALSE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t h)
{
    if (!h) return pdFALSE;
    return pthread_mutex_unlock(&h->m) == 0 ? pdTRUE : pdFALSE;
}
