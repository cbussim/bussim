/* モックFSP（ホスト結合試験用）。実FSP 5.1 の API 名・型に合わせた
 * 最小の代替。実機では生成 hal_data.h を使う。 */
#ifndef MOCK_HAL_DATA_H
#define MOCK_HAL_DATA_H

#include <stdint.h>
#include <stdbool.h>

typedef int fsp_err_t;
#define FSP_SUCCESS 0

typedef enum { TIMER_EVENT_CYCLE_END = 1, TIMER_EVENT_OTHER = 2 } timer_event_t;
typedef struct { timer_event_t event; void *p_context; } timer_callback_args_t;
typedef struct { int dummy; } timer_cfg_t;
typedef struct { uint32_t counter; int state; } timer_status_t;
typedef struct { int id; } gpt_instance_ctrl_t;   /* id: 0=logic 1=start 2=hc */

typedef struct { int dummy; } external_irq_cfg_t;
typedef struct { void *p_context; } external_irq_callback_args_t;
typedef struct { int id; } external_irq_instance_ctrl_t;  /* id: 3=rd 4=hc */

extern gpt_instance_ctrl_t g_logic_timer_ctrl, g_start_timer_ctrl, g_hc_timer_ctrl;
extern const timer_cfg_t g_logic_timer_cfg, g_start_timer_cfg, g_hc_timer_cfg;
extern external_irq_instance_ctrl_t g_ext_irq_rd_ctrl, g_ext_irq_hc_ctrl, g_ext_irq_wr_ctrl;
extern const external_irq_cfg_t g_ext_irq_rd_cfg, g_ext_irq_hc_cfg, g_ext_irq_wr_cfg;

fsp_err_t R_GPT_Open(gpt_instance_ctrl_t *p_ctrl, timer_cfg_t const *p_cfg);
fsp_err_t R_GPT_Start(gpt_instance_ctrl_t *p_ctrl);
fsp_err_t R_GPT_Stop(gpt_instance_ctrl_t *p_ctrl);
fsp_err_t R_GPT_StatusGet(gpt_instance_ctrl_t *p_ctrl, timer_status_t *p_status);
fsp_err_t R_GPT_PeriodSet(gpt_instance_ctrl_t *p_ctrl, uint32_t period_counts);
fsp_err_t R_GPT_CallbackSet(gpt_instance_ctrl_t *p_ctrl,
                            void (*p_callback)(timer_callback_args_t *),
                            void *p_context, timer_callback_args_t *p_callback_memory);
fsp_err_t R_ICU_ExternalIrqOpen(external_irq_instance_ctrl_t *p_ctrl, external_irq_cfg_t const *p_cfg);
fsp_err_t R_ICU_ExternalIrqEnable(external_irq_instance_ctrl_t *p_ctrl);
fsp_err_t R_ICU_ExternalIrqCallbackSet(external_irq_instance_ctrl_t *p_ctrl,
                                       void (*p_callback)(external_irq_callback_args_t *),
                                       void *p_context, external_irq_callback_args_t *p_callback_memory);

/* モックの観測・制御（mock_fsp.c） */
extern uint32_t mock_gpt_counter;        /* 論理タイマの生カウンタ */
extern int mock_calls[16];               /* 関数ID別の呼出回数 */
extern uint32_t mock_last_period[3];     /* タイマ別の最終 PeriodSet 値 */
enum { MC_GPT_OPEN=0, MC_GPT_START, MC_GPT_STOP, MC_GPT_PERIODSET, MC_GPT_CALLBACKSET,
       MC_ICU_OPEN, MC_ICU_ENABLE, MC_ICU_CALLBACKSET };
void mock_reset(void);

/* 失敗注入（P-3 試験用）：mock_fail_api が MC_* と一致し、かつ
 * mock_fail_instance が対象コントロールの id と一致する呼出し
 * （instance が -1 なら全対象）だけが失敗値 MOCK_FAIL_ERR を返す。
 * -1 = 注入なし（mock_reset で解除される） */
#define MOCK_FAIL_ERR 1
extern int mock_fail_api;
extern int mock_fail_instance;

/* 遅延注入（P-2 競合試験用）：次の R_GPT_Stop 呼出しで一度だけ
 * mock_stop_delay_ms ミリ秒眠り、その後自動で解除される。
 * 発火したことは mock_stop_delay_seen で観測できる。
 * 実機では長い engine_step に相当する状況を、モック境界の
 * 遅延で再現可能に作るための試験専用機構（製品コードではない） */
extern int mock_stop_delay_ms;
extern volatile int mock_stop_delay_seen;

#endif
