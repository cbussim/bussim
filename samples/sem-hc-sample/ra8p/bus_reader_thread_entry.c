/* Combined sample (RA8P): the semaphore exchange and the 100 us
 * health-check exchange running at the same time.
 *
 * Base: the health-check sample's project (itself a copy of the
 * interrupt bus sample). This thread first initialises the health
 * check exactly as in the standalone sample - STC output P101,
 * ANS input P100 (ICU ch2), GPT hardware timer at a 500 ms period,
 * DWT time base - and then runs the semaphore exchange, which never
 * returns.
 *
 * The health check keeps its own dedicated lines and its
 * interrupt-driven answer path: nothing in the semaphore's tick
 * waits sits between an STC pulse and the answer. What this sample
 * measures is whether the 100 us answer deadline still holds while
 * the bus exchange runs.
 *
 * Pin note: the semaphore's CLEAR is P712 (CN2.29) in this combined
 * build, not P101 - P101 carries STC here. One wire is added for
 * CLEAR (RA8P CN2.29 to RA8D CN2.50).
 *
 * MON1 / MON2 belong to the semaphore exchange (see sem_sample.h);
 * the health check's state is read from HC-REPORT. The standalone
 * health-check sample blinked MON1 per answer; the combined build
 * does not, so that the semaphore's fault display keeps its meaning.
 *
 * If the health-check initialisation fails, g_hc_halted is set and
 * the semaphore still runs; the state is visible in HC-REPORT.
 */

#include "bus_reader_thread.h"
#include "b2_observe.h"
#include "sample_bus.h"
#include "hal_data.h"

#define SEM_D       0
#define SEM_COMBINED 1
#define SEM_CLEAR   BSP_IO_PORT_07_PIN_12    /* P712 (CN2.29): CLEAR */
#include "sem_sample.h"

#define HC_STC_PIN     BSP_IO_PORT_01_PIN_01    /* P101 (CN3.23) */
#define HC_ANS_PIN     BSP_IO_PORT_01_PIN_00    /* P100 (CN3.24) */

/* bus_reader entry function (combined sample, RA8P) */
/* pvParameters contains TaskHandle_t */
void bus_reader_thread_entry(void * pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    timer_info_t info;
    uint32_t     counts;

    b2_start_blink(0U, 1U, 2U);

    /* STC idle High before the pin becomes an output. */
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, HC_STC_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, HC_STC_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    /* ANS input: runtime setting, input + IRQ enable (ISEL to ICU). */
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, HC_ANS_PIN,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);

    /* DWT cycle counter for the period / latency measurement. */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT       = 0U;
    DWT->CTRL        |= DWT_CTRL_CYCCNTENA_Msk;

    if ((FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_external_irq2_ctrl, &g_external_irq2_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_external_irq2_ctrl)))
    {
        g_hc_halted = 1U;
    }

    if (0U == g_hc_halted)
    {
        if (FSP_SUCCESS != R_GPT_Open(&g_hc_timer_ctrl, &g_hc_timer_cfg))
        {
            g_hc_halted = 1U;
        }
        else if (FSP_SUCCESS != R_GPT_InfoGet(&g_hc_timer_ctrl, &info))
        {
            g_hc_halted = 1U;
        }
        else
        {
            /* 500 ms from the timer's actual count clock. The 100 us
             * figure of this sample is the response deadline, not the
             * period (design record, 2026-11-04 correction). */
            g_hc_gpt_clk    = info.clock_frequency;
            counts          = info.clock_frequency / 2U;
            g_hc_gpt_counts = counts;
            if ((FSP_SUCCESS != R_GPT_PeriodSet(&g_hc_timer_ctrl, counts)) ||
                (FSP_SUCCESS != R_GPT_Start(&g_hc_timer_ctrl)))
            {
                g_hc_halted = 1U;
            }
        }
    }

    /* The semaphore exchange takes this thread from here; it never
     * returns. The GPT and ANS interrupt paths keep running on
     * their own. */
    sem_run();
}
