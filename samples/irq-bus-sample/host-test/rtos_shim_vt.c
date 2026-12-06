/* Virtual-time FreeRTOS/BSP shim for the claim-sample host test.
 *
 * Each sample task runs in its own host thread, but only one
 * task runs at a time: a task runs until it blocks (vTaskDelay
 * or a BSP software delay), then the scheduler in the test main
 * advances the virtual clock to the earliest wake time and runs
 * the due tasks in a fixed order. This models the two boards as
 * independent processors whose only coupling is the bus wires
 * (pin writes deliver IRQ callbacks synchronously, in the
 * receiving side's context, like a real interrupt).
 */
#include "FreeRTOS.h"
#include "task.h"
#include "hal_data.h"
#include "harness.h"

#include <pthread.h>

pthread_mutex_t g_sched_mtx = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t  g_sched_cond = PTHREAD_COND_INITIALIZER;
uint64_t g_now_us = 0;
__thread task_ctx_t * tls_task = NULL;

static task_ctx_t * s_tasks = NULL;

void harness_register_task(task_ctx_t * t)
{
    t->next = s_tasks;
    s_tasks = t;
}

task_ctx_t * harness_task_of_side(int side)
{
    task_ctx_t * t;
    for (t = s_tasks; NULL != t; t = t->next)
    {
        if ((t->side == side) && t->irq_ctx)
        {
            return t;
        }
    }
    return NULL;
}

uint64_t harness_now_us(void)
{
    return g_now_us;
}

static int s_all_started = 0;

void harness_scheduler_started(void)
{
    pthread_mutex_lock(&g_sched_mtx);
    s_all_started = 1;
    pthread_mutex_unlock(&g_sched_mtx);
}

/* Block the calling task for delta_us of virtual time.
 *
 * Fast path: if the wake time is earlier than every other
 * task's wake time, no other task can run before it (on the
 * real boards the other CPU is simply still waiting), so the
 * passage of time is unobservable and the clock advances
 * locally without a scheduler handoff. This keeps sub-tick
 * busy delays (RD/WR pulses, data setup) from costing a full
 * thread round trip each. The full handoff happens as soon as
 * the wake time reaches another task's wake time, so the
 * interleaving at every observable point is unchanged. */
void harness_block_for(uint64_t delta_us)
{
    task_ctx_t * t = tls_task;
    uint64_t wake;
    if (NULL == t)
    {
        return;
    }
    pthread_mutex_lock(&g_sched_mtx);
    wake = g_now_us + delta_us;
    if (s_all_started)
    {
        uint64_t min_other = UINT64_MAX;
        task_ctx_t * o;
        int others_blocked = 1;
        for (o = s_tasks; NULL != o; o = o->next)
        {
            if (o == t)
            {
                continue;
            }
            if (!o->blocked)
            {
                others_blocked = 0;
                break;
            }
            if (o->wake_us < min_other)
            {
                min_other = o->wake_us;
            }
        }
        if (others_blocked && (wake < min_other))
        {
            g_now_us = wake;
            pthread_mutex_unlock(&g_sched_mtx);
            return;
        }
    }
    t->wake_us = wake;
    t->blocked = 1;
    t->block_seq++;
    pthread_cond_broadcast(&g_sched_cond);
    while (!t->turn)
    {
        pthread_cond_wait(&t->cond, &g_sched_mtx);
    }
    t->turn = 0;
    t->blocked = 0;
    pthread_mutex_unlock(&g_sched_mtx);
}

void vTaskDelay(TickType_t ticks)
{
    if ((0U == ticks) || (NULL == tls_task))
    {
        return;
    }
    harness_block_for((uint64_t) ticks * (uint64_t) tls_task->tick_us);
}

TickType_t xTaskGetTickCount(void)
{
    if (NULL == tls_task)
    {
        return 0U;
    }
    return (TickType_t) (g_now_us / (uint64_t) tls_task->tick_us);
}

/* BSP busy delays are real elapsed time on the board; in the
 * harness the delaying task blocks for that long and the other
 * board's task runs meanwhile, as on the real pair. */
void R_BSP_SoftwareDelay(uint32_t delay, int units)
{
    uint64_t us = (BSP_DELAY_UNITS_MILLISECONDS == units)
                  ? (uint64_t) delay * 1000ULL : (uint64_t) delay;
    if (0ULL != us)
    {
        harness_block_for(us);
    }
}

/* ---- critical sections / interrupt mask (per side) ---- */

static int s_crit[3];    /* indexed by side */

int harness_crit_depth(int side)
{
    return s_crit[side];
}

void harness_critical_enter(void)
{
    if (NULL != tls_task)
    {
        s_crit[tls_task->side]++;
    }
}

void harness_critical_exit(void)
{
    if (NULL != tls_task)
    {
        int side = tls_task->side;
        if (s_crit[side] > 0)
        {
            s_crit[side]--;
        }
        if (0 == s_crit[side])
        {
            harness_deliver_pending(side);
        }
    }
}

void __disable_irq(void)
{
    harness_critical_enter();
}

void __enable_irq(void)
{
    harness_critical_exit();
}

void __DSB(void)
{
}
