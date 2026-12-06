/* ホスト構文確認専用のスタブ（実機では MCU の iodefine.h を使う） */
#ifndef STUB_IODEFINE_H
#define STUB_IODEFINE_H

#include <stdint.h>

typedef struct { volatile uint16_t PODR, PDR, PIDR; } r_port_t;
extern r_port_t r_port1_obj, r_port2_obj, r_port3_obj, r_port5_obj, r_port6_obj, r_porta_obj;
#define R_PORT1 (&r_port1_obj)
#define R_PORT2 (&r_port2_obj)
#define R_PORT3 (&r_port3_obj)
#define R_PORT5 (&r_port5_obj)
#define R_PORT6 (&r_port6_obj)
#define R_PORT10 (&r_porta_obj)   /* PORTA = PORT10 */

#endif
