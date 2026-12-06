/* Host-test FSP stub (hal_data.h replacement). API names and
 * types follow the real FSP, as in fw-ra8d-backend/test/mock.
 * Pins are modelled as wires shared between the two boards:
 * see hal_stub.c for the (side, pin) -> wire map. The side of a
 * call is taken from the calling task (thread-local), and IRQ
 * callbacks are delivered with the receiving side's context, so
 * pin reads inside a callback resolve on the receiving board. */
#ifndef HOSTTEST_HAL_DATA_H
#define HOSTTEST_HAL_DATA_H

#include <stdint.h>
#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"

typedef int fsp_err_t;
#define FSP_SUCCESS 0
#define FSP_ERR     1

#define FSP_PARAMETER_NOT_USED(x) ((void) (x))

typedef uint32_t bsp_io_port_pin_t;
typedef enum { BSP_IO_LEVEL_LOW = 0, BSP_IO_LEVEL_HIGH = 1 } bsp_io_level_t;

/* Pin constants: (port << 8) | pin. Only the pins the sample
 * pair uses are defined. */
#define BSP_IO_PORT_01_PIN_00 ((bsp_io_port_pin_t) ((1u << 8) | 0u))
#define BSP_IO_PORT_01_PIN_01 ((bsp_io_port_pin_t) ((1u << 8) | 1u))
#define BSP_IO_PORT_01_PIN_02 ((bsp_io_port_pin_t) ((1u << 8) | 2u))
#define BSP_IO_PORT_01_PIN_03 ((bsp_io_port_pin_t) ((1u << 8) | 3u))
#define BSP_IO_PORT_01_PIN_12 ((bsp_io_port_pin_t) ((1u << 8) | 12u))
#define BSP_IO_PORT_01_PIN_13 ((bsp_io_port_pin_t) ((1u << 8) | 13u))
#define BSP_IO_PORT_01_PIN_14 ((bsp_io_port_pin_t) ((1u << 8) | 14u))
#define BSP_IO_PORT_01_PIN_15 ((bsp_io_port_pin_t) ((1u << 8) | 15u))
#define BSP_IO_PORT_02_PIN_06 ((bsp_io_port_pin_t) ((2u << 8) | 6u))
#define BSP_IO_PORT_03_PIN_00 ((bsp_io_port_pin_t) ((3u << 8) | 0u))
#define BSP_IO_PORT_03_PIN_01 ((bsp_io_port_pin_t) ((3u << 8) | 1u))
#define BSP_IO_PORT_03_PIN_02 ((bsp_io_port_pin_t) ((3u << 8) | 2u))
#define BSP_IO_PORT_03_PIN_03 ((bsp_io_port_pin_t) ((3u << 8) | 3u))
#define BSP_IO_PORT_03_PIN_08 ((bsp_io_port_pin_t) ((3u << 8) | 8u))
#define BSP_IO_PORT_04_PIN_00 ((bsp_io_port_pin_t) ((4u << 8) | 0u))
#define BSP_IO_PORT_05_PIN_05 ((bsp_io_port_pin_t) ((5u << 8) | 5u))
#define BSP_IO_PORT_05_PIN_06 ((bsp_io_port_pin_t) ((5u << 8) | 6u))
#define BSP_IO_PORT_05_PIN_09 ((bsp_io_port_pin_t) ((5u << 8) | 9u))
#define BSP_IO_PORT_05_PIN_10 ((bsp_io_port_pin_t) ((5u << 8) | 10u))
#define BSP_IO_PORT_06_PIN_01 ((bsp_io_port_pin_t) ((6u << 8) | 1u))
#define BSP_IO_PORT_06_PIN_02 ((bsp_io_port_pin_t) ((6u << 8) | 2u))
#define BSP_IO_PORT_06_PIN_03 ((bsp_io_port_pin_t) ((6u << 8) | 3u))
#define BSP_IO_PORT_06_PIN_04 ((bsp_io_port_pin_t) ((6u << 8) | 4u))
#define BSP_IO_PORT_06_PIN_05 ((bsp_io_port_pin_t) ((6u << 8) | 5u))
#define BSP_IO_PORT_06_PIN_06 ((bsp_io_port_pin_t) ((6u << 8) | 6u))
#define BSP_IO_PORT_06_PIN_07 ((bsp_io_port_pin_t) ((6u << 8) | 7u))
#define BSP_IO_PORT_06_PIN_09 ((bsp_io_port_pin_t) ((6u << 8) | 9u))
#define BSP_IO_PORT_06_PIN_10 ((bsp_io_port_pin_t) ((6u << 8) | 10u))
#define BSP_IO_PORT_06_PIN_11 ((bsp_io_port_pin_t) ((6u << 8) | 11u))
#define BSP_IO_PORT_06_PIN_12 ((bsp_io_port_pin_t) ((6u << 8) | 12u))
#define BSP_IO_PORT_06_PIN_13 ((bsp_io_port_pin_t) ((6u << 8) | 13u))
#define BSP_IO_PORT_06_PIN_14 ((bsp_io_port_pin_t) ((6u << 8) | 14u))
#define BSP_IO_PORT_06_PIN_15 ((bsp_io_port_pin_t) ((6u << 8) | 15u))
#define BSP_IO_PORT_08_PIN_09 ((bsp_io_port_pin_t) ((8u << 8) | 9u))
#define BSP_IO_PORT_08_PIN_13 ((bsp_io_port_pin_t) ((8u << 8) | 13u))
#define BSP_IO_PORT_10_PIN_00 ((bsp_io_port_pin_t) ((10u << 8) | 0u))
#define BSP_IO_PORT_10_PIN_07 ((bsp_io_port_pin_t) ((10u << 8) | 7u))
#define BSP_IO_PORT_10_PIN_08 ((bsp_io_port_pin_t) ((10u << 8) | 8u))
#define BSP_IO_PORT_10_PIN_10 ((bsp_io_port_pin_t) ((10u << 8) | 10u))
#define BSP_IO_PORT_10_PIN_11 ((bsp_io_port_pin_t) ((10u << 8) | 11u))
#define BSP_IO_PORT_10_PIN_12 ((bsp_io_port_pin_t) ((10u << 8) | 12u))
#define BSP_IO_PORT_10_PIN_13 ((bsp_io_port_pin_t) ((10u << 8) | 13u))
#define BSP_IO_PORT_10_PIN_14 ((bsp_io_port_pin_t) ((10u << 8) | 14u))

#define IOPORT_CFG_PORT_DIRECTION_INPUT  (0x1u)
#define IOPORT_CFG_PORT_DIRECTION_OUTPUT (0x2u)
#define IOPORT_CFG_IRQ_ENABLE            (0x4u)

typedef struct { int dummy; } ioport_instance_ctrl_t;
extern ioport_instance_ctrl_t g_ioport_ctrl;

typedef struct { int dummy; } external_irq_cfg_t;
typedef struct { void * p_context; } external_irq_callback_args_t;
typedef struct { int id; } external_irq_instance_ctrl_t;

/* Slave-side (RA8D) interrupt objects. */
extern external_irq_instance_ctrl_t g_ext_irq_clear_ctrl;
extern external_irq_instance_ctrl_t g_ext_irq_wr_ctrl;
extern const external_irq_cfg_t g_ext_irq_clear_cfg;
extern const external_irq_cfg_t g_ext_irq_wr_cfg;

/* Master-side (RA8P) interrupt objects. */
extern external_irq_instance_ctrl_t g_external_irq0_ctrl;
extern external_irq_instance_ctrl_t g_external_irq2_ctrl;
extern const external_irq_cfg_t g_external_irq0_cfg;
extern const external_irq_cfg_t g_external_irq2_cfg;

fsp_err_t R_IOPORT_PinCfg(ioport_instance_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, uint32_t cfg);
fsp_err_t R_IOPORT_PinWrite(ioport_instance_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, bsp_io_level_t level);
fsp_err_t R_IOPORT_PinRead(ioport_instance_ctrl_t * p_ctrl, bsp_io_port_pin_t pin, bsp_io_level_t * p_level);
fsp_err_t R_ICU_ExternalIrqOpen(external_irq_instance_ctrl_t * p_ctrl, external_irq_cfg_t const * p_cfg);
fsp_err_t R_ICU_ExternalIrqEnable(external_irq_instance_ctrl_t * p_ctrl);

#define BSP_DELAY_UNITS_MICROSECONDS (0)
#define BSP_DELAY_UNITS_MILLISECONDS (1)
void R_BSP_SoftwareDelay(uint32_t delay, int units);

/* CMSIS-style intrinsics the slave uses (in real FSP these come
 * from the core header pulled in by hal_data.h). */
void __disable_irq(void);
void __enable_irq(void);
void __DSB(void);

#endif
