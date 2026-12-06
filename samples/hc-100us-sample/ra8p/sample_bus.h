/* 100 us health-check exchange sample (RA8P: STC sender / timer side).
 *
 * Shared state between the GPT timer callback and the ANS IRQ callback
 * (both interrupt context), the master thread and the report thread.
 * See the design document (hc-100us-sample-design-2026-11-30).
 *
 * The RA8P sends STC from a GPT hardware-timer interrupt every
 * 100 us; the RA8D answers immediately by toggling the ANS line.
 * Period and latency are measured with the DWT cycle counter
 * (CPU 1 GHz, so 1 count = 1 ns):
 *   period  = time between successive GPT callback executions
 *   latency = GPT callback execution -> ANS edge callback execution
 */
#ifndef SAMPLE_BUS_H
#define SAMPLE_BUS_H

#include <stdint.h>

typedef struct st_hc_snapshot
{
    uint32_t sent;                         /* STC pulses sent */
    uint32_t ans;                          /* ANS edges received */
    uint32_t miss;                         /* STC with no answer by the next STC */
    uint32_t over;                         /* answers slower than the 100 us deadline */
    uint32_t stray;                        /* ANS edges with no STC outstanding */
    uint32_t per_min;                      /* GPT period [ns] */
    uint32_t per_max;
    uint32_t per_avg;
    uint32_t lat_min;                      /* answer latency [ns] */
    uint32_t lat_max;
    uint32_t lat_avg;
    uint32_t seconds;                      /* seconds since the exchange started */
} hc_snapshot_t;

extern volatile uint32_t g_hc_sent;
extern volatile uint32_t g_hc_ans;
extern volatile uint32_t g_hc_miss;
extern volatile uint32_t g_hc_over;
extern volatile uint32_t g_hc_halted;      /* 1: initialisation failed, exchange not running */
extern volatile uint32_t g_hc_gpt_counts;  /* GPT period counts actually set */
extern volatile uint32_t g_hc_gpt_clk;     /* GPT count clock [Hz], from R_GPT_InfoGet */
extern volatile uint32_t g_hc_seconds;

/* Copy the statistics into p_out with interrupts briefly masked, and
 * compute the averages. */
void hc_snapshot(hc_snapshot_t * p_out);

#endif
