/* Combined sample (RA8D): the semaphore exchange and the 100 us
 * health-check exchange running at the same time.
 *
 * Base: the health-check sample's presenter (itself from the
 * interrupt bus sample). sample_present_run() first arms the
 * health check exactly as in the standalone sample - STC input
 * P510 (ICU ch3, falling edge), ANS output P509 toggled inside the
 * STC callback - and then runs the semaphore exchange, which never
 * returns. The answer path stays interrupt-driven and independent
 * of the semaphore's tick waits; that independence is what this
 * sample measures.
 *
 * Pin note: the semaphore's CLEAR is P712 (CN2.50) in this combined
 * build, not P510 - P510 carries STC here. One wire is added for
 * CLEAR (RA8P CN2.29 to RA8D CN2.50). P509 is the ANS output, so
 * the semaphore leaves it alone (SEM_COMBINED).
 *
 * MON1 / MON2 belong to the semaphore exchange (see sem_sample.h).
 * If the health-check initialisation fails, this side does not
 * answer and does not start the exchange either; MON2 stays off.
 */

#include "sample_present.h"

#include "hal_data.h"
#include "FreeRTOS.h"
#include "task.h"

#define SAMPLE_ANS_PIN     BSP_IO_PORT_05_PIN_09    /* P509 (CN2.18): ANS to the master */
#define SAMPLE_STC_PIN     BSP_IO_PORT_05_PIN_10    /* P510 (CN2.17): STC from the master (IRQ3) */

#define SEM_D       1
#define SEM_COMBINED 1
#define SEM_CLEAR   BSP_IO_PORT_07_PIN_12    /* P712 (CN2.50): CLEAR */
#include "sem_sample.h"

volatile uint32_t g_hc_sl_recv       = 0U;          /* STC received (= answers given) */
volatile uint32_t g_hc_sl_init_fault = 0U;

static volatile bsp_io_level_t s_ans_level = BSP_IO_LEVEL_LOW;

/* STC callback (interrupt context): answer immediately by toggling
 * ANS. One STC, one edge. */
void sample_clear_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);

    s_ans_level = (BSP_IO_LEVEL_LOW == s_ans_level) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_ANS_PIN, s_ans_level);
    g_hc_sl_recv++;
}

/* WR input (IRQ4) is configured in the project but not used as an
 * interrupt by this sample (the semaphore polls WR); the symbol
 * must exist for the generated configuration. */
void sample_wr_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);
}

void sample_present_run(void)
{
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_ANS_PIN, BSP_IO_LEVEL_LOW);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_ANS_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    /* STC input: runtime setting, input + IRQ enable (ISEL to ICU). */
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_STC_PIN,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);

    if ((FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_ext_irq_clear_ctrl, &g_ext_irq_clear_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_ext_irq_clear_ctrl)))
    {
        g_hc_sl_init_fault = 1U;    /* do not answer, do not start */
        while (1)
        {
            vTaskDelay(pdMS_TO_TICKS(100U));
        }
    }

    /* The semaphore exchange takes over from here; it never
     * returns. The STC interrupt keeps answering on its own. */
    sem_run();
}
