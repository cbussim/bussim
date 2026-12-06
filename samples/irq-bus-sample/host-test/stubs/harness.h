/* Internal interface between the host-test stubs and the test
 * main. Not included by the sample sources. */
#ifndef HOSTTEST_HARNESS_H
#define HOSTTEST_HARNESS_H

#include <stdint.h>
#include <pthread.h>

#define SIDE_SLAVE  1
#define SIDE_MASTER 2

/* ---- virtual-time scheduler (rtos_shim_vt.c) ---- */

typedef struct task_ctx
{
    int side;                    /* SIDE_SLAVE / SIDE_MASTER */
    int irq_ctx;                 /* 1 for the two bus tasks (IRQ delivery context) */
    uint32_t tick_us;            /* this task's tick length */
    uint64_t wake_us;            /* blocked until g_now_us >= wake_us */
    uint64_t block_seq;          /* incremented on every fresh block */
    int blocked;                 /* task is inside a blocking call */
    int turn;                    /* scheduler grant */
    pthread_cond_t cond;
    struct task_ctx * next;
} task_ctx_t;

extern pthread_mutex_t g_sched_mtx;
extern pthread_cond_t  g_sched_cond;   /* signalled when a task blocks */
extern uint64_t g_now_us;              /* virtual clock (microseconds) */
extern __thread task_ctx_t * tls_task;

void harness_register_task(task_ctx_t * t);
task_ctx_t * harness_task_of_side(int side);
void harness_block_for(uint64_t delta_us);
void harness_scheduler_started(void);
uint64_t harness_now_us(void);
int harness_crit_depth(int side);
void harness_deliver_pending(int side);

/* ---- pin layer (hal_stub.c) ---- */

void harness_pins_init(void);
uint32_t harness_conflict_count(void);       /* entries into both-sides-driving */
uint64_t harness_conflict_first_us(void);
uint32_t harness_deferred_count(void);       /* IRQ deliveries deferred by a critical section */
uint32_t harness_unexpected_write_count(void);
/* Minimum separations actually observed on the wires (case (a) evidence). */
uint64_t harness_min_claim_to_offer_us(void); /* CLEAR fall -> next VALID_A rise */
uint64_t harness_min_vafall_to_claim_us(void);/* VALID_A fall -> next CLEAR fall */
void harness_dump_trace(void);                /* ring of recent wire events, to stderr */

/* ---- report capture (sockets_stub.c) ---- */
const char * harness_last_report(void);
uint32_t harness_report_send_count(void);

#endif
