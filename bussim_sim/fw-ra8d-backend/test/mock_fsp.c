/* mock_fsp.c -- モックFSPの実装（呼出記録と論理タイマ） */
#define _DEFAULT_SOURCE
#include "hal_data.h"
#include "iodefine.h"

#include <unistd.h>

gpt_instance_ctrl_t g_logic_timer_ctrl = { 0 };
gpt_instance_ctrl_t g_start_timer_ctrl = { 1 };
gpt_instance_ctrl_t g_hc_timer_ctrl    = { 2 };
static const timer_cfg_t s_tcfg = { 0 };
const timer_cfg_t g_logic_timer_cfg = { 0 };
const timer_cfg_t g_start_timer_cfg = { 0 };
const timer_cfg_t g_hc_timer_cfg    = { 0 };
external_irq_instance_ctrl_t g_ext_irq_rd_ctrl = { 3 };
external_irq_instance_ctrl_t g_ext_irq_hc_ctrl = { 4 };
external_irq_instance_ctrl_t g_ext_irq_wr_ctrl = { 5 };
static const external_irq_cfg_t s_ecfg = { 0 };
const external_irq_cfg_t g_ext_irq_rd_cfg = { 0 };
const external_irq_cfg_t g_ext_irq_hc_cfg = { 0 };
const external_irq_cfg_t g_ext_irq_wr_cfg = { 0 };

r_port_t r_port1_obj, r_port2_obj, r_port3_obj, r_port5_obj, r_port6_obj, r_port10_obj;

uint32_t mock_gpt_counter;
int      mock_calls[16];
uint32_t mock_last_period[3];
int      mock_fail_api = -1;
int      mock_fail_instance = -1;
int      mock_stop_delay_ms;
volatile int mock_stop_delay_seen;

static int mock_should_fail(int api, int id)
{
    return mock_fail_api == api &&
           (mock_fail_instance < 0 || mock_fail_instance == id);
}

void mock_reset(void)
{
    mock_gpt_counter = 0;
    for (int i = 0; i < 16; i++) mock_calls[i] = 0;
    for (int i = 0; i < 3; i++) mock_last_period[i] = 0;
    mock_fail_api = -1;
    mock_fail_instance = -1;
    mock_stop_delay_ms = 0;
    mock_stop_delay_seen = 0;
    r_port1_obj = (r_port_t) { 0 };
    r_port2_obj = (r_port_t) { 0 };
    r_port3_obj = (r_port_t) { 0 };
    r_port5_obj = (r_port_t) { 0 };
    r_port6_obj = (r_port_t) { 0 };
    r_port10_obj = (r_port_t) { 0 };
    r_port10_obj.PIDR = (1u << 10);   /* WR（PA10）は非活性＝High が初期状態 */
    (void) s_tcfg; (void) s_ecfg;
}

fsp_err_t R_GPT_Open(gpt_instance_ctrl_t *p_ctrl, timer_cfg_t const *p_cfg)
{ (void) p_cfg; mock_calls[MC_GPT_OPEN]++;
  return mock_should_fail(MC_GPT_OPEN, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS; }

fsp_err_t R_GPT_Start(gpt_instance_ctrl_t *p_ctrl)
{ mock_calls[MC_GPT_START]++;
  return mock_should_fail(MC_GPT_START, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS; }

fsp_err_t R_GPT_Stop(gpt_instance_ctrl_t *p_ctrl)
{ mock_calls[MC_GPT_STOP]++;
  if (mock_stop_delay_ms > 0) {
      int d = mock_stop_delay_ms;
      mock_stop_delay_ms = 0;
      mock_stop_delay_seen = 1;
      usleep((useconds_t) d * 1000u);
  }
  return mock_should_fail(MC_GPT_STOP, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS; }

fsp_err_t R_GPT_StatusGet(gpt_instance_ctrl_t *p_ctrl, timer_status_t *p_status)
{
    (void) p_ctrl;
    p_status->counter = mock_gpt_counter;
    p_status->state = 1;
    return FSP_SUCCESS;
}

fsp_err_t R_GPT_PeriodSet(gpt_instance_ctrl_t *p_ctrl, uint32_t period_counts)
{
    mock_calls[MC_GPT_PERIODSET]++;
    if (mock_should_fail(MC_GPT_PERIODSET, p_ctrl->id)) return MOCK_FAIL_ERR;
    if (p_ctrl->id >= 0 && p_ctrl->id < 3) mock_last_period[p_ctrl->id] = period_counts;
    return FSP_SUCCESS;
}

fsp_err_t R_GPT_CallbackSet(gpt_instance_ctrl_t *p_ctrl,
                            void (*p_callback)(timer_callback_args_t *),
                            void *p_context, timer_callback_args_t *p_callback_memory)
{
    (void) p_callback; (void) p_context; (void) p_callback_memory;
    mock_calls[MC_GPT_CALLBACKSET]++;
    return mock_should_fail(MC_GPT_CALLBACKSET, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS;
}

fsp_err_t R_ICU_ExternalIrqOpen(external_irq_instance_ctrl_t *p_ctrl, external_irq_cfg_t const *p_cfg)
{ (void) p_cfg; mock_calls[MC_ICU_OPEN]++;
  return mock_should_fail(MC_ICU_OPEN, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS; }

fsp_err_t R_ICU_ExternalIrqEnable(external_irq_instance_ctrl_t *p_ctrl)
{ mock_calls[MC_ICU_ENABLE]++;
  return mock_should_fail(MC_ICU_ENABLE, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS; }

fsp_err_t R_ICU_ExternalIrqCallbackSet(external_irq_instance_ctrl_t *p_ctrl,
                                       void (*p_callback)(external_irq_callback_args_t *),
                                       void *p_context, external_irq_callback_args_t *p_callback_memory)
{
    (void) p_callback; (void) p_context; (void) p_callback_memory;
    mock_calls[MC_ICU_CALLBACKSET]++;
    return mock_should_fail(MC_ICU_CALLBACKSET, p_ctrl->id) ? MOCK_FAIL_ERR : FSP_SUCCESS;
}
