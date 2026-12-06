/*
 * board_sim_ra8p.c -- シミュレーター（RA8P、FPGA役）ボード層の実装
 *
 * FSP（hal_data.h の生成インスタンス）、FreeRTOS+TCP、Cortex-M85 の
 * DWT、ポートレジスタに触るのはこのファイルだけに閉じる。
 * 設計の正本は board_sim_ra8p.h の冒頭（ピン割当と提示規律）。
 */

#include "board_sim_ra8p.h"

#include <string.h>

#include "hal_data.h"          /* FSP生成（ポートレジスタ定義はデバイスヘッダ経由） */
#include "FreeRTOS_IP.h"       /* FreeRTOS+TCP */
#include "FreeRTOS_Sockets.h"

/* ------------------------------------------------------------------ */
/* DWTサイクルカウンタ（受信側 board_ra8p.c と同じ実装）               */
/* ------------------------------------------------------------------ */

#define REG_DEMCR        (*(volatile uint32_t *) 0xE000EDFCu)
#define REG_DWT_CTRL     (*(volatile uint32_t *) 0xE0001000u)
#define REG_DWT_CYCCNT   (*(volatile uint32_t *) 0xE0001004u)
#define DEMCR_TRCENA     (1u << 24)
#define DWT_CYCCNTENA    (1u << 0)

static void sim_dwt_start(void)
{
    REG_DEMCR    |= DEMCR_TRCENA;
    REG_DWT_CYCCNT = 0u;
    REG_DWT_CTRL  |= DWT_CYCCNTENA;
}

uint32_t sim_cycle_now(void)
{
    return REG_DWT_CYCCNT;
}

uint32_t sim_us_to_cycles(uint32_t us)
{
    return us * (BUSMOCK_TX_CPU_HZ / 1000000u);
}

/* ------------------------------------------------------------------ */
/* データ駆動（board_sim_ra8p.h のポート対応どおり）                   */
/* RA8D バックエンドの drive_word と同じく PODR を直接書く。           */
/* データピンは pin_data.c で GPIO 出力に設定済みの前提。              */
/* ------------------------------------------------------------------ */

#define P3_DATA_MASK    (0x0007u)   /* bit2=D0, bit1=D1, bit0=D2 */
#define P1_DATA_MASK    (0xF000u)   /* bit12..15 = D3..D6 */
#define P6_DATA_MASK    (0x3E00u)   /* bit9=D7, bit10..13 = D12..D15 */
#define PA_DATA_MASK    (0x7800u)   /* bit11..14 = D8..D11 */

void sim_drive_word(uint16_t w)
{
    uint32_t p3 = ((uint32_t) (w & 0x0001u) << 2) |
                  ((uint32_t) (w & 0x0002u)) |
                  ((uint32_t) (w & 0x0004u) >> 2);
    uint32_t p1 = ((uint32_t) (w >> 3) & 0x000Fu) << 12;
    uint32_t p6 = (((uint32_t) (w >> 7) & 0x0001u) << 9) |
                  (((uint32_t) (w >> 12) & 0x000Fu) << 10);
    uint32_t pa = ((uint32_t) (w >> 8) & 0x000Fu) << 11;

    R_PORT3->PODR  = (uint16_t) ((R_PORT3->PODR & (uint16_t) ~P3_DATA_MASK) | (p3 & P3_DATA_MASK));
    R_PORT1->PODR  = (uint16_t) ((R_PORT1->PODR & (uint16_t) ~P1_DATA_MASK) | (p1 & P1_DATA_MASK));
    R_PORT6->PODR  = (uint16_t) ((R_PORT6->PODR & (uint16_t) ~P6_DATA_MASK) | (p6 & P6_DATA_MASK));
    R_PORT10->PODR = (uint16_t) ((R_PORT10->PODR & (uint16_t) ~PA_DATA_MASK) | (pa & PA_DATA_MASK));
}

/* ------------------------------------------------------------------ */
/* RD 線（PA07 = PORT10 bit7。GPIO 入力として PIDR を読む）           */
/* ------------------------------------------------------------------ */

#define RD_PORT_BIT     (7u)

bool sim_rd_asserted(void)
{
    /* アクティブロー：物理 Low の間がアサート */
    return ((R_PORT10->PIDR >> RD_PORT_BIT) & 0x1u) == 0u;
}

/* ------------------------------------------------------------------ */
/* 報告用UDP（受信側 board_ra8p.c と同じ実装）                         */
/* ------------------------------------------------------------------ */

static Socket_t s_report_socket = FREERTOS_INVALID_SOCKET;

bool sim_udp_open(void)
{
    if (s_report_socket != FREERTOS_INVALID_SOCKET)
    {
        return true;
    }
    s_report_socket = FreeRTOS_socket(FREERTOS_AF_INET,
                                      FREERTOS_SOCK_DGRAM,
                                      FREERTOS_IPPROTO_UDP);
    return (s_report_socket != FREERTOS_INVALID_SOCKET);
}

bool sim_udp_send(const void * data, uint32_t len)
{
    struct freertos_sockaddr addr;
    BaseType_t sent;

    if (s_report_socket == FREERTOS_INVALID_SOCKET)
    {
        return false;
    }
    memset(&addr, 0, sizeof addr);
    addr.sin_addr = FreeRTOS_inet_addr(BUSMOCK_TX_REPORT_IP);
    addr.sin_port = FreeRTOS_htons(BUSMOCK_TX_REPORT_PORT);

    sent = FreeRTOS_sendto(s_report_socket, data, (size_t) len, 0,
                           &addr, (socklen_t) sizeof addr);
    return (sent == (BaseType_t) len);
}

/* ------------------------------------------------------------------ */
/* 初期化                                                              */
/* ------------------------------------------------------------------ */

void sim_board_init(void)
{
    sim_dwt_start();
    sim_drive_word(SIM_IDLE_WORD); /* 起動直後からアイドル語を駆動する */
}
