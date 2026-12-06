/*
 * comm_board_ra8p.c -- 通信テスト（RA8P）ボード層の実装
 *
 * FSP（hal_data.h の生成インスタンス）と FreeRTOS+TCP に触るのは
 * このファイルだけに閉じる。対抗側本体 board_ra8p.c の型に倣った。
 *
 * 前提（configuration.xml 側。詳細は comm_test_ra8p.c 冒頭）：
 *   - 外部バス：CS領域をSRAM（非同期）デバイスとして設定。
 *     TODO(P-14): CS領域と読出／書出アドレスの対応を確定させる
 *   - 外部割込み：IRQ0（P400、CN2.11）→インスタンス名 g_sector_irq、
 *     コールバック comm_test_irq0_callback（comm_test_ra8p.c 側）
 *   - Ethernet ch0（RMAC）＋ FreeRTOS+TCP。自局IPは .201 に変更
 */

#include "comm_board_ra8p.h"

#include <string.h>

#include "hal_data.h"          /* FSP生成：g_sector_irq */
#include "FreeRTOS.h"
#include "FreeRTOS_IP.h"       /* FreeRTOS+TCP */
#include "FreeRTOS_Sockets.h"

/* ------------------------------------------------------------------ */
/* バス読み書き（固定アドレスを7回叩く。FIFO口の想定、P-14仮置き）    */
/* ------------------------------------------------------------------ */

void comm_board_bus_read7(uint16_t words_out[BUSMOCK_MSG_WORDS])
{
    volatile uint16_t * p_port =
        (volatile uint16_t *) (uintptr_t) COMM_TEST_BUS_RD_ADDR;
    uint32_t i;

    for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
    {
        words_out[i] = *p_port;
    }
}

void comm_board_bus_write7(const uint16_t words[BUSMOCK_MSG_WORDS])
{
    volatile uint16_t * p_port =
        (volatile uint16_t *) (uintptr_t) COMM_TEST_BUS_WR_ADDR;
    uint32_t i;

    for (i = 0u; i < BUSMOCK_MSG_WORDS; i++)
    {
        *p_port = words[i];
    }
}

/* ------------------------------------------------------------------ */
/* UDP（FreeRTOS+TCP）                                                 */
/* 送信と受信でソケットを分ける（送信タスク／受信タスクが別々に        */
/* 使うため。受信側だけ bind する）。                                  */
/* ------------------------------------------------------------------ */

static Socket_t s_tx_socket = FREERTOS_INVALID_SOCKET;
static Socket_t s_rx_socket = FREERTOS_INVALID_SOCKET;
static Socket_t s_def_socket = FREERTOS_INVALID_SOCKET;

bool comm_board_udp_open(void)
{
    struct freertos_sockaddr addr;
    TickType_t recv_timeout = pdMS_TO_TICKS(100u);
    TickType_t def_timeout = (TickType_t) 1u; /* 定義受信は覗き見用に最短 */

    if ((s_tx_socket != FREERTOS_INVALID_SOCKET) &&
        (s_rx_socket != FREERTOS_INVALID_SOCKET) &&
        (s_def_socket != FREERTOS_INVALID_SOCKET))
    {
        return true;
    }

    if (s_tx_socket == FREERTOS_INVALID_SOCKET)
    {
        s_tx_socket = FreeRTOS_socket(FREERTOS_AF_INET,
                                      FREERTOS_SOCK_DGRAM,
                                      FREERTOS_IPPROTO_UDP);
        if (s_tx_socket == FREERTOS_INVALID_SOCKET)
        {
            return false;
        }
    }

    if (s_rx_socket == FREERTOS_INVALID_SOCKET)
    {
        s_rx_socket = FreeRTOS_socket(FREERTOS_AF_INET,
                                      FREERTOS_SOCK_DGRAM,
                                      FREERTOS_IPPROTO_UDP);
        if (s_rx_socket == FREERTOS_INVALID_SOCKET)
        {
            return false;
        }
        (void) FreeRTOS_setsockopt(s_rx_socket, 0, FREERTOS_SO_RCVTIMEO,
                                   &recv_timeout, sizeof(recv_timeout));

        memset(&addr, 0, sizeof addr);
        addr.sin_port = FreeRTOS_htons(COMM_TEST_UDP_PORT);
        if (FreeRTOS_bind(s_rx_socket, &addr, (socklen_t) sizeof addr) != 0)
        {
            return false;
        }
    }

    if (s_def_socket == FREERTOS_INVALID_SOCKET)
    {
        s_def_socket = FreeRTOS_socket(FREERTOS_AF_INET,
                                       FREERTOS_SOCK_DGRAM,
                                       FREERTOS_IPPROTO_UDP);
        if (s_def_socket == FREERTOS_INVALID_SOCKET)
        {
            return false;
        }
        (void) FreeRTOS_setsockopt(s_def_socket, 0, FREERTOS_SO_RCVTIMEO,
                                   &def_timeout, sizeof(def_timeout));

        memset(&addr, 0, sizeof addr);
        addr.sin_port = FreeRTOS_htons(COMM_PKT_DEF_UDP_PORT);
        if (FreeRTOS_bind(s_def_socket, &addr, (socklen_t) sizeof addr) != 0)
        {
            return false;
        }
    }
    return true;
}

int32_t comm_board_pktdef_recv(uint8_t * p_buf, uint32_t cap)
{
    BaseType_t n;

    if (s_def_socket == FREERTOS_INVALID_SOCKET)
    {
        return -1;
    }
    n = FreeRTOS_recvfrom(s_def_socket, p_buf, (size_t) cap, 0, NULL, NULL);
    if (n < 0)
    {
        /* タイムアウトは「定義なし」として 0 に寄せる（udp_recv と同じ） */
        return 0;
    }
    return (int32_t) n;
}

bool comm_board_udp_send(const void * p_data, uint32_t len)
{
    struct freertos_sockaddr addr;
    BaseType_t sent;

    if (s_tx_socket == FREERTOS_INVALID_SOCKET)
    {
        return false;
    }
    memset(&addr, 0, sizeof addr);
    addr.sin_addr = FreeRTOS_inet_addr(COMM_TEST_SERVER_IP);
    addr.sin_port = FreeRTOS_htons(COMM_TEST_UDP_PORT);

    sent = FreeRTOS_sendto(s_tx_socket, p_data, (size_t) len, 0,
                           &addr, (socklen_t) sizeof addr);
    return (sent == (BaseType_t) len);
}

int32_t comm_board_udp_recv(uint8_t * p_buf, uint32_t cap)
{
    BaseType_t n;

    if (s_rx_socket == FREERTOS_INVALID_SOCKET)
    {
        return -1;
    }
    n = FreeRTOS_recvfrom(s_rx_socket, p_buf, (size_t) cap, 0, NULL, NULL);
    if (n < 0)
    {
        /* 受信タイムアウトは FreeRTOS+TCP では 0 または負値で返る。
         * 疎通テストではどちらも「データ無し」として扱う（0に寄せる）。
         * TODO: 実機で戻り値の出方を確認し、異常系と切り分けること */
        return 0;
    }
    return (int32_t) n;
}

/* ------------------------------------------------------------------ */
/* 初期化                                                              */
/* ------------------------------------------------------------------ */

void comm_board_init(void)
{
    /* 外部割込みの開始。コールバック登録は configuration.xml 側。 */
    (void) g_sector_irq.p_api->open(g_sector_irq.p_ctrl, g_sector_irq.p_cfg);
    (void) g_sector_irq.p_api->enable(g_sector_irq.p_ctrl);
}
