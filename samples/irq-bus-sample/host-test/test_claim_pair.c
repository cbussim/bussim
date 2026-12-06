/* Host harness for the IRQ bus claim sample pair (spec section
 * 17 item 4). Runs the real sample sources of both boards
 * against the wire model in hal_stub.c, in virtual time:
 *
 *   case a1: B WR interleave at the s_offer_active boundary,
 *            scheduler order slave -> master, equal 1 ms ticks.
 *   case a2: same, scheduler order master -> slave.
 *   case a3: same as a1, slave tick shortened by
 *            HARNESS_SLAVE_TICK_US (independent board clocks).
 *   case b : end-of-run convergence (B stops at
 *            SAMPLE_B_STOP_MS as defined in sample_bus.h, the
 *            FIFO empties, two more status blocks arrive).
 *
 * Assertions are sampled whenever all tasks are blocked, i.e.
 * between scheduler steps, so every read is race-free.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>

#include "sample_bus.h"
#include "harness.h"

#ifndef HARNESS_SLAVE_TICK_US
#define HARNESS_SLAVE_TICK_US 1000
#endif

/* Slave-side counters (defined in sample_present.c). */
extern volatile uint32_t g_sample_sl_blk_b;
extern volatile uint32_t g_sample_sl_words_b;
extern volatile uint32_t g_sample_sl_ng_b;
extern volatile uint32_t g_sample_sl_anom;
extern volatile uint32_t g_sample_sl_to;
extern volatile uint32_t g_sample_sl_init_fault;

/* Report task flag (defined in b3_report.c). */
extern volatile uint8_t g_b3_net_ready;

void sample_present_run(void);
void bus_reader_thread_entry(void * pvParameters);
void b3_report_run(void);

/* ---- tasks ---- */

static task_ctx_t s_slave_ctx;
static task_ctx_t s_master_ctx;
static task_ctx_t s_report_ctx;

static void * slave_main(void * arg)
{
    (void) arg;
    tls_task = &s_slave_ctx;
    harness_register_task(&s_slave_ctx);
    sample_present_run();
    return NULL;
}

static void * master_main(void * arg)
{
    (void) arg;
    tls_task = &s_master_ctx;
    harness_register_task(&s_master_ctx);
    bus_reader_thread_entry(NULL);
    return NULL;
}

static void * report_main(void * arg)
{
    (void) arg;
    tls_task = &s_report_ctx;
    harness_register_task(&s_report_ctx);
    b3_report_run();
    return NULL;
}

/* ---- assertion state ---- */

static uint32_t s_status_count = 0;
static uint32_t s_last_st_ack = 0xFFFFFFFFU;
static uint32_t s_last_st_clm = 0xFFFFFFFFU;
static uint32_t s_max_dack = 0;
static uint32_t s_max_dclm = 0;
static const char * s_fail = NULL;
static char s_fail_detail[160];

static void fail(const char * what, uint32_t value)
{
    if (NULL == s_fail)
    {
        s_fail = what;
        snprintf(s_fail_detail, sizeof(s_fail_detail), "%s (value %lu) at t=%llu ms",
                 what, (unsigned long) value,
                 (unsigned long long) (g_now_us / 1000ULL));
    }
}

static void check_invariants(void)
{
    if (harness_conflict_count() > 0U)
    {
        fail("data-bus conflict (both sides driving)", harness_conflict_count());
    }
    if (0U != g_sample_halted)
    {
        fail("master halted", g_sample_halted);
    }
    if (0U != g_sample_ng_a)
    {
        fail("master A mismatches (ngA)", g_sample_ng_a);
    }
    if (0U != g_sample_to_a)
    {
        fail("master A wait timeouts (toA)", g_sample_to_a);
    }
    if (0U != g_sample_to_b)
    {
        fail("master B flow-guard timeouts (toB)", g_sample_to_b);
    }
    if (0U != g_sample_st_ng_b)
    {
        fail("slave B mismatches at status (stNgB)", g_sample_st_ng_b);
    }
    if (0U != g_sample_st_anom)
    {
        fail("slave anomalies at status (stAnom)", g_sample_st_anom);
    }
    if (0U != g_sample_st_ring_over)
    {
        fail("slave ring overruns (rov)", g_sample_st_ring_over);
    }
    if (0U != g_sample_sl_anom)
    {
        fail("slave anomalies (ack while not serving)", g_sample_sl_anom);
    }
    if (0U != g_sample_sl_ng_b)
    {
        fail("slave B mismatches", g_sample_sl_ng_b);
    }
    if (0U != g_sample_sl_init_fault)
    {
        fail("slave init fault", g_sample_sl_init_fault);
    }

    /* A new status block has been decoded when the slave's
     * snapshot tuple moves. Sample the collation diffs then. */
    if ((g_sample_st_clear_ack != s_last_st_ack) || (g_sample_st_clear_claim != s_last_st_clm))
    {
        s_last_st_ack = g_sample_st_clear_ack;
        s_last_st_clm = g_sample_st_clear_claim;
        s_status_count++;
        if (g_sample_ack_diff > s_max_dack)
        {
            s_max_dack = g_sample_ack_diff;
        }
        if (g_sample_claim_diff > s_max_dclm)
        {
            s_max_dclm = g_sample_claim_diff;
        }
        if (0U != g_sample_ack_diff)
        {
            fail("dAck at a status boundary", g_sample_ack_diff);
        }
        if (0U != g_sample_claim_diff)
        {
            fail("dClm at a status boundary", g_sample_claim_diff);
        }
    }
}

/* ---- scheduler ---- */

static void wait_blocked(task_ctx_t * t, const char * who)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 20;
    while (!t->blocked)
    {
        if (ETIMEDOUT == pthread_cond_timedwait(&g_sched_cond, &g_sched_mtx, &ts))
        {
            fprintf(stderr, "WATCHDOG: %s did not block within 20 s wall time (t=%llu ms)\n",
                    who, (unsigned long long) (g_now_us / 1000ULL));
            harness_dump_trace();
            exit(3);
        }
    }
}

/* Run the scheduler until limit_us of virtual time, an assertion
 * failure, or stop_check() reporting done (returns 1). */
static int run_scheduler(uint64_t limit_us, task_ctx_t ** order, int (* stop_check)(void))
{
    uint64_t last_progress = 0;

    pthread_mutex_lock(&g_sched_mtx);
    wait_blocked(&s_slave_ctx, "slave");
    wait_blocked(&s_master_ctx, "master");
    wait_blocked(&s_report_ctx, "report");
    pthread_mutex_unlock(&g_sched_mtx);
    harness_scheduler_started();
    pthread_mutex_lock(&g_sched_mtx);

    for ( ; ; )
    {
        int i;
        uint64_t next = UINT64_MAX;

        check_invariants();
        if (NULL != s_fail)
        {
            pthread_mutex_unlock(&g_sched_mtx);
            return 0;
        }
        if ((NULL != stop_check) && stop_check())
        {
            pthread_mutex_unlock(&g_sched_mtx);
            return 1;
        }
        if (g_now_us >= limit_us)
        {
            pthread_mutex_unlock(&g_sched_mtx);
            return 0;
        }

        for (i = 0; i < 3; i++)
        {
            if (order[i]->wake_us < next)
            {
                next = order[i]->wake_us;
            }
        }
        if (next > g_now_us)
        {
            g_now_us = next;
        }

        for (i = 0; i < 3; i++)
        {
            task_ctx_t * t = order[i];
            if (t->blocked && (t->wake_us <= g_now_us))
            {
                /* Grant the turn, then wait for a FRESH block:
                 * the blocked flag alone is stale (it still
                 * shows the previous block until the task wakes
                 * and consumes the turn), so the block sequence
                 * number is what proves the task ran its step. */
                uint64_t seq = t->block_seq;
                struct timespec ts;
                t->turn = 1;
                pthread_cond_signal(&t->cond);
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += 20;
                while (!(t->blocked && (t->block_seq != seq)))
                {
                    if (ETIMEDOUT == pthread_cond_timedwait(&g_sched_cond, &g_sched_mtx, &ts))
                    {
                        fprintf(stderr, "WATCHDOG: granted task did not block again within 20 s (t=%llu ms)\n",
                                (unsigned long long) (g_now_us / 1000ULL));
                        pthread_mutex_unlock(&g_sched_mtx);
                        harness_dump_trace();
                        exit(3);
                    }
                }
            }
        }

        if ((g_now_us - last_progress) >= 30000000ULL)
        {
            last_progress = g_now_us;
            fprintf(stderr, "  ... t=%llu ms blkA=%lu blkB=%lu status=%lu fin=%lu\n",
                    (unsigned long long) (g_now_us / 1000ULL),
                    (unsigned long) g_sample_blk_a,
                    (unsigned long) g_sample_blk_b,
                    (unsigned long) s_status_count,
                    (unsigned long) g_sample_final);
        }
    }
}

/* ---- case (b) stop condition ---- */

static uint64_t s_fin_seen_us = 0;
static uint32_t s_blk_b_at_fin = 0;
static uint32_t s_blk_a_at_fin = 0;

static int fin_settled(void)
{
    if (0U == g_sample_final)
    {
        return 0;
    }
    if (0ULL == s_fin_seen_us)
    {
        s_fin_seen_us = g_now_us;
        s_blk_b_at_fin = g_sample_blk_b;
        s_blk_a_at_fin = g_sample_blk_a;
        return 0;
    }
    /* Keep running 3 s past the final collation to confirm the
     * B totals stay frozen while A traffic continues. */
    return (g_now_us - s_fin_seen_us) >= 3000000ULL;
}

/* ---- summary ---- */

static void print_summary(const char * case_name, int pass)
{
    uint64_t min_co = harness_min_claim_to_offer_us();
    uint64_t min_vc = harness_min_vafall_to_claim_us();
    printf("CASE %s: %s\n", case_name, pass ? "PASS" : "FAIL");
    if (NULL != s_fail)
    {
        printf("  first failure: %s\n", s_fail_detail);
    }
    printf("  virtual time %llu ms, status blocks %lu\n",
           (unsigned long long) (g_now_us / 1000ULL), (unsigned long) s_status_count);
    printf("  blkA=%lu wA=%lu wATot=%lu ngA=%lu blkB=%lu wB=%lu\n",
           (unsigned long) g_sample_blk_a, (unsigned long) g_sample_words_a,
           (unsigned long) g_sample_words_a_total, (unsigned long) g_sample_ng_a,
           (unsigned long) g_sample_blk_b, (unsigned long) g_sample_words_b);
    printf("  dAck(max)=%lu dClm(max)=%lu fin=%lu dBlkB=%lu dWB=%lu\n",
           (unsigned long) s_max_dack, (unsigned long) s_max_dclm,
           (unsigned long) g_sample_final, (unsigned long) g_sample_b_blk_diff,
           (unsigned long) g_sample_b_word_diff);
    printf("  bClm=%lu bYld=%lu bDef=%lu aAbt=%lu rov=%lu stAnom=%lu slAnom=%lu toA=%lu toB=%lu halt=%lu\n",
           (unsigned long) g_sample_b_claim, (unsigned long) g_sample_b_yield,
           (unsigned long) g_sample_b_defer, (unsigned long) g_sample_st_offer_abort,
           (unsigned long) g_sample_st_ring_over, (unsigned long) g_sample_st_anom,
           (unsigned long) g_sample_sl_anom, (unsigned long) g_sample_to_a,
           (unsigned long) g_sample_to_b, (unsigned long) g_sample_halted);
    printf("  conflicts=%lu deferredIRQ=%lu unexpectedPinWrites=%lu reports=%lu\n",
           (unsigned long) harness_conflict_count(), (unsigned long) harness_deferred_count(),
           (unsigned long) harness_unexpected_write_count(),
           (unsigned long) harness_report_send_count());
    if (UINT64_MAX != min_vc)
    {
        printf("  min VALID_A fall -> CLEAR fall: %llu us\n", (unsigned long long) min_vc);
    }
    if (UINT64_MAX != min_co)
    {
        printf("  min CLEAR fall -> VALID_A rise: %llu us\n", (unsigned long long) min_co);
    }
    printf("  last SMP-REPORT: %s\n", harness_last_report());
    fflush(stdout);
}

int main(int argc, char ** argv)
{
    const char * case_name = (argc > 1) ? argv[1] : "a1";
    int master_first = (0 == strcmp(case_name, "a2"));
    int is_b = (0 == strcmp(case_name, "b"));
    uint64_t limit_us = is_b ? 340000000ULL : 210000000ULL;
    const char * lim = getenv("HARNESS_LIMIT_MS");
    if (NULL != lim)
    {
        limit_us = (uint64_t) strtoul(lim, NULL, 10) * 1000ULL;
    }
    task_ctx_t * order[3];
    pthread_t th;
    int pass;

    memset(&s_slave_ctx, 0, sizeof(s_slave_ctx));
    memset(&s_master_ctx, 0, sizeof(s_master_ctx));
    memset(&s_report_ctx, 0, sizeof(s_report_ctx));
    s_slave_ctx.side = SIDE_SLAVE;
    s_slave_ctx.irq_ctx = 1;
    s_slave_ctx.tick_us = HARNESS_SLAVE_TICK_US;
    s_master_ctx.side = SIDE_MASTER;
    s_master_ctx.irq_ctx = 1;
    s_master_ctx.tick_us = 1000U;
    s_report_ctx.side = SIDE_MASTER;
    s_report_ctx.irq_ctx = 0;
    s_report_ctx.tick_us = 1000U;
    pthread_cond_init(&s_slave_ctx.cond, NULL);
    pthread_cond_init(&s_master_ctx.cond, NULL);
    pthread_cond_init(&s_report_ctx.cond, NULL);

    harness_pins_init();
    g_b3_net_ready = 1U;

    if (0 != pthread_create(&th, NULL, slave_main, NULL)) { perror("slave"); return 2; }
    pthread_detach(th);
    if (0 != pthread_create(&th, NULL, master_main, NULL)) { perror("master"); return 2; }
    pthread_detach(th);
    if (0 != pthread_create(&th, NULL, report_main, NULL)) { perror("report"); return 2; }
    pthread_detach(th);

    if (master_first)
    {
        order[0] = &s_master_ctx; order[1] = &s_slave_ctx; order[2] = &s_report_ctx;
    }
    else
    {
        order[0] = &s_slave_ctx; order[1] = &s_master_ctx; order[2] = &s_report_ctx;
    }

    (void) run_scheduler(limit_us, order, is_b ? fin_settled : NULL);

    if (is_b)
    {
        pass = (NULL == s_fail) && (0U != g_sample_final) &&
               (0U == g_sample_b_blk_diff) && (0U == g_sample_b_word_diff) &&
               (g_sample_blk_b >= 500U) &&
               (g_sample_blk_b == s_blk_b_at_fin) && (g_sample_blk_a > s_blk_a_at_fin);
        if ((NULL == s_fail) && (0U == g_sample_final))
        {
            fail("fin never set before the time limit", 0U);
        }
        if ((NULL == s_fail) && (g_sample_blk_b != s_blk_b_at_fin))
        {
            fail("B blocks kept growing after fin", g_sample_blk_b);
        }
    }
    else
    {
        pass = (NULL == s_fail) && (s_status_count >= 100U) &&
               (g_sample_blk_a >= 1500U) && (g_sample_blk_b >= 300U);
        if ((NULL == s_fail) && !pass)
        {
            fail("traffic evidence below threshold (status/blkA/blkB)", s_status_count);
        }
    }

    print_summary(case_name, pass);
    if (!pass)
    {
        harness_dump_trace();
    }
    return pass ? 0 : 1;
}
