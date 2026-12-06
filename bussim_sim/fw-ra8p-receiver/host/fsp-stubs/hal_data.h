/*
 * hal_data.h -- コンパイル確認用スタブ（実物ではない）
 *
 * board_ra8p.c の FSP 依存部（IOPORT、外部割込みインスタンス、
 * R_BUS レジスタ）をホストでコンパイル確認するためだけの最小宣言。
 * 特に BUSSIM_IRQ_ENABLED=1 ＋ BUSMOCK_RX_READY_MODE=2 の経路は
 * 実機プロジェクトでしか現れず、未検証のままベンチへ持ち込むと
 * 構築エラーがベンチで出る。本スタブは型と名前の整合だけを見る
 * もので、レジスタのビット位置や動作は実物を表さない。
 */
#ifndef HOST_STUB_HAL_DATA_H
#define HOST_STUB_HAL_DATA_H

#include <stdint.h>
#include <stddef.h>

/* ---- IOPORT ---- */
typedef struct { int dummy; } ioport_ctrl_t;
extern ioport_ctrl_t g_ioport_ctrl;

typedef uint32_t bsp_io_port_pin_t;
typedef enum { BSP_IO_LEVEL_LOW = 0, BSP_IO_LEVEL_HIGH = 1 } bsp_io_level_t;

int R_IOPORT_PinWrite(ioport_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, bsp_io_level_t level);
int R_IOPORT_PinRead(ioport_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, bsp_io_level_t * p_level);

/* ---- 外部割込み（r_icu） ---- */
typedef struct { void * p_context; } external_irq_callback_args_t;

typedef struct
{
    int (* open)(void * p_ctrl, const void * p_cfg);
    int (* enable)(void * p_ctrl);
} stub_external_irq_api_t;

typedef struct
{
    void * p_ctrl;
    const void * p_cfg;
    const stub_external_irq_api_t * p_api;
} external_irq_instance_t;

extern external_irq_instance_t g_sector_irq;
extern external_irq_instance_t g_reply_irq;

/* ---- R_BUS（CSC） ---- */
typedef struct { volatile uint32_t MOD, WCR1, WCR2; } stub_bus_csa_t;
typedef struct { volatile uint32_t CR; } stub_bus_csb_t;
typedef struct { stub_bus_csa_t CSa[8]; stub_bus_csb_t CSb[8]; } stub_bus_t;
extern stub_bus_t stub_bus_obj;
#define R_BUS (&stub_bus_obj)

#define R_BUS_CSa_WCR1_CSRWAIT_Pos   (0u)
#define R_BUS_CSa_WCR1_CSWWAIT_Pos   (8u)
#define R_BUS_CSa_WCR1_CSPRWAIT_Pos  (16u)
#define R_BUS_CSa_WCR1_CSPWWAIT_Pos  (24u)
#define R_BUS_CSa_WCR2_CSON_Pos      (0u)
#define R_BUS_CSa_WCR2_WDON_Pos      (4u)
#define R_BUS_CSa_WCR2_WRON_Pos      (8u)
#define R_BUS_CSa_WCR2_RDON_Pos      (12u)
#define R_BUS_CSa_WCR2_AWAIT_Pos     (16u)
#define R_BUS_CSa_WCR2_WDOFF_Pos     (20u)
#define R_BUS_CSa_WCR2_CSWOFF_Pos    (24u)
#define R_BUS_CSa_WCR2_CSROFF_Pos    (28u)
#define R_BUS_CSb_CR_EXENB_Pos       (0u)

#endif /* HOST_STUB_HAL_DATA_H */
