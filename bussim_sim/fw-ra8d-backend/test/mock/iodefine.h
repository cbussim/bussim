/* モックレジスタ（ホスト結合試験用）。ポートは通常メモリ。 */
#ifndef MOCK_IODEFINE_H
#define MOCK_IODEFINE_H

#include <stdint.h>

typedef struct { volatile uint16_t PODR, PDR, PIDR; } r_port_t;
extern r_port_t r_port1_obj, r_port2_obj, r_port3_obj, r_port5_obj, r_port6_obj, r_port10_obj;
#define R_PORT1  (&r_port1_obj)
#define R_PORT2  (&r_port2_obj)
#define R_PORT3  (&r_port3_obj)
#define R_PORT5  (&r_port5_obj)
#define R_PORT6  (&r_port6_obj)
#define R_PORT10 (&r_port10_obj)

#endif
