/* 100 us health-check exchange sample (RA8D: answering side).
 * See the design document (hc-100us-sample-design-2026-11-30).
 *
 * The RA8P sends STC every 100 us from a hardware-timer interrupt.
 * This side answers immediately: the STC interrupt callback toggles
 * the ANS line once per STC, inside the callback itself. This side
 * has no periodic timer; the main loop only keeps the LEDs.
 *
 *   STC input  P510 (CN2.17), ICU ch3, falling edge
 *   ANS output P509 (CN2.18), toggled per STC
 *   MON1 = P809: toggles on every STC received (1 Hz at the 500 ms period)
 *   MON2 = P813: lit while this side runs; stays off when the
 *                initialisation failed
 * (AP-RA8D-0A board manual section 2.5.1: MON1 = P809, MON2 = P813,
 * High = lit.)
 */

#include "sample_present.h"

#include "hal_data.h"
#include "FreeRTOS.h"
#include "task.h"

#define SAMPLE_ANS_PIN     BSP_IO_PORT_05_PIN_09    /* P509 (CN2.18): ANS to the master */
#define SAMPLE_STC_PIN     BSP_IO_PORT_05_PIN_10    /* P510 (CN2.17): STC from the master (IRQ3) */
#define SAMPLE_MON1_PIN    BSP_IO_PORT_08_PIN_09    /* P809: MON1 (board manual 2.5.1) */
#define SAMPLE_MON2_PIN    BSP_IO_PORT_08_PIN_13    /* P813: MON2 (board manual 2.5.1) */

#define SAMPLE_MON1_DIV    (1U)                     /* toggles on every STC received */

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

/* WR input (IRQ4) is configured in the project but not used by this
 * exchange; the symbol must exist for the generated configuration. */
void sample_wr_callback(external_irq_callback_args_t * p_args)
{
    FSP_PARAMETER_NOT_USED(p_args);
}

void sample_present_run(void)
{
    uint32_t last_div = 0U;
    bsp_io_level_t mon1 = BSP_IO_LEVEL_LOW;

    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_ANS_PIN, BSP_IO_LEVEL_LOW);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_ANS_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_MON1_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_MON2_PIN, IOPORT_CFG_PORT_DIRECTION_OUTPUT);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON1_PIN, BSP_IO_LEVEL_LOW);
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON2_PIN, BSP_IO_LEVEL_LOW);
    /* STC input: runtime setting, input + IRQ enable (ISEL to ICU). */
    (void) R_IOPORT_PinCfg(&g_ioport_ctrl, SAMPLE_STC_PIN,
                           IOPORT_CFG_PORT_DIRECTION_INPUT | IOPORT_CFG_IRQ_ENABLE);

    if ((FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_ext_irq_clear_ctrl, &g_ext_irq_clear_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_ext_irq_clear_ctrl)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqOpen(&g_ext_irq_wr_ctrl, &g_ext_irq_wr_cfg)) ||
        (FSP_SUCCESS != R_ICU_ExternalIrqEnable(&g_ext_irq_wr_ctrl)))
    {
        g_hc_sl_init_fault = 1U;    /* do not answer; MON2 stays off */
        while (1)
        {
            vTaskDelay(pdMS_TO_TICKS(100U));
        }
    }

    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON2_PIN, BSP_IO_LEVEL_HIGH);

    while (1)
    {
        uint32_t div = g_hc_sl_recv / SAMPLE_MON1_DIV;
        if (div != last_div)
        {
            last_div = div;
            mon1     = (BSP_IO_LEVEL_LOW == mon1) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, SAMPLE_MON1_PIN, mon1);
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}
