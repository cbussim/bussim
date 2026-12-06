#include "bus_reader_thread.h"
#include "b2_observe.h"
#include "sample_bus.h"
#include "hal_data.h"

/* 100 us health-check exchange sample (RA8P: STC sender / timer side).
 *
 * This thread initialises the exchange and then only keeps the
 * visible state: the GPT hardware timer produces the 500 ms cycle
 * by itself (see sample_bus.c for the callbacks).
 *
 *   - STC output P101 (CN3.23), idle High, 2 us Low pulse per cycle
 *   - ANS input  P100 (CN3.24), ICU ch2, both edges
 *   - MON1 (P303) toggles on every answer (1 Hz at the 500 ms period)
 *   - MON2 is handled by the report path, as in the earlier samples
 *
 * If any initialisation step fails, the exchange is not started and
 * g_hc_halted is set; the report keeps running so the state is
 * visible from the PC as well.
 */

#define HC_STC_PIN     BSP_IO_PORT_01_PIN_01    /* P101 (CN3.23) */
#define HC_ANS_PIN     BSP_IO_PORT_01_PIN_00    /* P100 (CN3.24) */
#define HC_MON1_PIN    BSP_IO_PORT_03_PIN_03    /* P303 */
#define HC_MON1_DIV    (1U)                     /* toggles on every answer */

/* bus_reader entry function (sample: 100 us exchange, timer side) */
/* pvParameters contains TaskHandle_t */
void bus_reader_thread_entry(void * pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    uint32_t   last_div = 0U;
    bsp_io_level_t mon1 = BSP_IO_LEVEL_LOW;
    TickType_t start_tick;
    timer_info_t info;
    uint32_t   counts;

    b2_start_blink(0U, 1U, 2U);

    /* STC idle High before the pin becomes an output. */
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, HC_STC_PIN, BSP_IO_LEVEL_HIGH);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, HC_STC_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, HC_MON1_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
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

    start_tick = xTaskGetTickCount();

    while (1)
    {
        uint32_t div;

        g_hc_seconds = (uint32_t) ((xTaskGetTickCount() - start_tick) * portTICK_PERIOD_MS / 1000U);

        div = g_hc_ans / HC_MON1_DIV;
        if (div != last_div)
        {
            last_div = div;
            mon1     = (BSP_IO_LEVEL_LOW == mon1) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, HC_MON1_PIN, mon1);
        }

        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}
