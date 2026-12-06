/*
 * host_notify_instance.c -- g_ext_irq_notify (受信スタブの通知割込み)
 * のホスト用インスタンス。モックFSP (mock_fsp.c) の
 * R_ICU_ExternalIrqOpen/Enable がそのまま受ける。
 */
#include "hal_data.h"

external_irq_instance_ctrl_t g_ext_irq_notify_ctrl = { 6 };
const external_irq_cfg_t g_ext_irq_notify_cfg = { 0 };
