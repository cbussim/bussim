/* 100 us health-check exchange sample (RA8P: STC sender / timer side).
 * See sample_bus.h.
 *
 * Interrupt-context work is kept minimal: the GPT callback timestamps,
 * updates the period statistics, drives the STC pulse and counts; the
 * ANS callback timestamps and updates the latency statistics. Neither
 * callback calls a FreeRTOS API.
 */

#include "sample_bus.h"

#include "hal_data.h"

#define HC_STC_PIN    BSP_IO_PORT_01_PIN_01    /* STC = P101 (CN3.23), output, active Low */

volatile uint32_t g_hc_sent       = 0U;
volatile uint32_t g_hc_ans        = 0U;
volatile uint32_t g_hc_miss       = 0U;
volatile uint32_t g_hc_over       = 0U;
volatile uint32_t g_hc_halted     = 0U;
volatile uint32_t g_hc_gpt_counts = 0U;
volatile uint32_t g_hc_gpt_clk    = 0U;
volatile uint32_t g_hc_seconds    = 0U;

static volatile uint32_t s_stray   = 0U;
static volatile uint32_t s_per_min = 0xFFFFFFFFU;
static volatile uint32_t s_per_max = 0U;
static volatile uint64_t s_per_sum = 0U;
static volatile uint32_t s_per_n   = 0U;
static volatile uint32_t s_lat_min = 0xFFFFFFFFU;
static volatile uint32_t s_lat_max = 0U;
static volatile uint64_t s_lat_sum = 0U;
static volatile uint32_t s_lat_n   = 0U;

static volatile uint32_t s_last_tick = 0U;
static volatile uint8_t  s_tick_seen = 0U;
static volatile uint32_t s_last_stc  = 0U;
static volatile uint8_t  s_waiting   = 0U;

/* IRQ0 callback: this input is not used by the exchange (the module is
 * not opened); the symbol must exist for the generated configuration. */
void sample_irq0_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);
}

/* IRQ2 callback (interrupt context): ANS edge from the RA8D.
 * The RA8D toggles ANS once per STC, so every edge is one answer. */
void sample_irq_callback(external_irq_callback_args_t * p_args)
{
    uint32_t now;
    uint32_t lat;

    FSP_PARAMETER_NOT_USED(p_args);
    now = DWT->CYCCNT;

    if (0U == s_waiting)
    {
        s_stray++;
        return;
    }
    s_waiting = 0U;

    lat = now - s_last_stc;    /* unsigned arithmetic: wrap-safe */
    if (lat < s_lat_min)
    {
        s_lat_min = lat;
    }
    if (lat > s_lat_max)
    {
        s_lat_max = lat;
    }
    s_lat_sum += lat;
    s_lat_n++;
    if (lat > 100000U)    /* the 100 us response deadline (CYCCNT: 1 count = 1 ns) */
    {
        g_hc_over++;
    }
    g_hc_ans++;
}

/* GPT callback (interrupt context): one STC every 500 ms.
 * Timestamps first, then the missed-answer check, then the pulse:
 * Low for 2 us (evaluation condition), back to High. */
void hc_timer_callback(timer_callback_args_t * p_args)
{
    uint32_t now;
    uint32_t per;

    FSP_PARAMETER_NOT_USED(p_args);
    now = DWT->CYCCNT;

    if (0U != s_tick_seen)
    {
        per = now - s_last_tick;    /* unsigned arithmetic: wrap-safe */
        if (per < s_per_min)
        {
            s_per_min = per;
        }
        if (per > s_per_max)
        {
            s_per_max = per;
        }
        s_per_sum += per;
        s_per_n++;
    }
    s_last_tick = now;
    s_tick_seen = 1U;

    if (0U != s_waiting)
    {
        /* The previous STC had no answer by this tick. */
        g_hc_miss++;
    }
    s_waiting  = 1U;
    s_last_stc = now;

    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, HC_STC_PIN, BSP_IO_LEVEL_LOW);
    R_BSP_SoftwareDelay(2U, BSP_DELAY_UNITS_MICROSECONDS);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, HC_STC_PIN, BSP_IO_LEVEL_HIGH);

    g_hc_sent++;
}

void hc_snapshot(hc_snapshot_t * p_out)
{
    __disable_irq();
    p_out->sent    = g_hc_sent;
    p_out->ans     = g_hc_ans;
    p_out->miss    = g_hc_miss;
    p_out->over    = g_hc_over;
    p_out->stray   = s_stray;
    p_out->per_min = (0U == s_per_n) ? 0U : s_per_min;
    p_out->per_max = s_per_max;
    p_out->per_avg = (0U == s_per_n) ? 0U : (uint32_t) (s_per_sum / s_per_n);
    p_out->lat_min = (0U == s_lat_n) ? 0U : s_lat_min;
    p_out->lat_max = s_lat_max;
    p_out->lat_avg = (0U == s_lat_n) ? 0U : (uint32_t) (s_lat_sum / s_lat_n);
    p_out->seconds = g_hc_seconds;
    __enable_irq();
}
