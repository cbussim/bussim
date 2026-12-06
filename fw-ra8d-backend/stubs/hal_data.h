/* ホスト構文確認専用のスタブ（実プロジェクトでは FSP 生成の hal_data.h を使う） */
#ifndef STUB_HAL_DATA_H
#define STUB_HAL_DATA_H

#include <stdint.h>
#include <stddef.h>

typedef int fsp_err_t;
#define FSP_SUCCESS 0

typedef struct { int dummy; } gpt_instance_ctrl_t;
typedef struct { int dummy; } timer_cfg_t;
typedef struct { uint32_t counter; } timer_status_t;
typedef enum { TIMER_EVENT_CYCLE_END = 1 } timer_event_t;
typedef struct { timer_event_t event; void *p_context; } timer_callback_args_t;

typedef struct { int dummy; } external_irq_instance_ctrl_t;
typedef struct { int dummy; } external_irq_cfg_t;
typedef struct { void *p_context; } external_irq_callback_args_t;

extern gpt_instance_ctrl_t g_logic_timer_ctrl, g_hc_timer_ctrl, g_start_timer_ctrl;
extern const timer_cfg_t g_logic_timer_cfg, g_hc_timer_cfg, g_start_timer_cfg;
extern external_irq_instance_ctrl_t g_ext_irq_rd_ctrl, g_ext_irq_hc_ctrl, g_ext_irq_wr_ctrl;
extern const external_irq_cfg_t g_ext_irq_rd_cfg, g_ext_irq_hc_cfg, g_ext_irq_wr_cfg;

fsp_err_t R_GPT_Open(gpt_instance_ctrl_t *p_ctrl, timer_cfg_t const *p_cfg);
fsp_err_t R_GPT_Start(gpt_instance_ctrl_t *p_ctrl);
fsp_err_t R_GPT_Stop(gpt_instance_ctrl_t *p_ctrl);
fsp_err_t R_GPT_StatusGet(gpt_instance_ctrl_t *p_ctrl, timer_status_t *p_status);
fsp_err_t R_GPT_PeriodSet(gpt_instance_ctrl_t *p_ctrl, uint32_t period_counts);
fsp_err_t R_GPT_CallbackSet(gpt_instance_ctrl_t *p_ctrl,
                            void (*p_callback)(timer_callback_args_t *),
                            void const *p_context, timer_callback_args_t *p_callback_memory);
fsp_err_t R_ICU_ExternalIrqOpen(external_irq_instance_ctrl_t *p_ctrl, external_irq_cfg_t const *p_cfg);
fsp_err_t R_ICU_ExternalIrqEnable(external_irq_instance_ctrl_t *p_ctrl);
fsp_err_t R_ICU_ExternalIrqCallbackSet(external_irq_instance_ctrl_t *p_ctrl,
                                        void (*p_callback)(external_irq_callback_args_t *),
                                        void const *p_context,
                                        external_irq_callback_args_t *p_callback_memory);

#endif
