/*
 * hal_data.h -- PCスタブ対向 (ホスト結合) 用。
 * fw-ra8d-backend/test/mock の hal_data.h に、受信スタブが使う
 * 通知割込み (g_ext_irq_notify) の宣言を足したもの。
 * 実装オブジェクトは host_notify_instance.c に置く。
 */
#ifndef HOST_INTEROP_HAL_DATA_H
#define HOST_INTEROP_HAL_DATA_H

#include "../../fw-ra8d-backend/test/mock/hal_data.h"
/* bussim_sim/src/iodefine.h は hal_data.h へ委譲する形のため、
 * レジスタ定義 (R_PORTx) もここで束ねて取り込む */
#include "../../fw-ra8d-backend/test/mock/iodefine.h"

extern external_irq_instance_ctrl_t g_ext_irq_notify_ctrl;
extern const external_irq_cfg_t g_ext_irq_notify_cfg;

#endif /* HOST_INTEROP_HAL_DATA_H */
