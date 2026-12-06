/* Sample report: periodic UDP report from the report thread.
 *
 * Waits for the network-ready flag, then sends one text line with the
 * sample counters to the PC every 5 s. Send results are counted on the
 * board; a failed send (negative return) turns MON2 off until a send
 * succeeds again, so the failure side (board vs. outside) is visible
 * on the board itself. A return of 0 is the ARP-deferred case and is
 * counted separately; it is not treated as a failure.
 */

#include "b3_report.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"
#include "hal_data.h"
#include "sample_bus.h"

volatile uint8_t  g_b3_net_ready     = 0U;
volatile uint32_t g_b3_send_ok       = 0U;
volatile uint32_t g_b3_send_deferred = 0U;
volatile uint32_t g_b3_send_ng       = 0U;

void b3_report_run(void)
{
    struct freertos_sockaddr dest;
    Socket_t                 sock = FREERTOS_INVALID_SOCKET;
    uint8_t                  dark = 0U;
    char                     text[768];
    int                      len;
    BaseType_t               sent;

    while (0U == g_b3_net_ready)
    {
        vTaskDelay(pdMS_TO_TICKS(100U));
    }

    memset(&dest, 0, sizeof(dest));
    dest.sin_family = FREERTOS_AF_INET;
    dest.sin_port   = FreeRTOS_htons(50011U);
    dest.sin_address.ulIP_IPv4 = FreeRTOS_inet_addr("192.168.1.100");

    for ( ; ; )
    {
        if (FREERTOS_INVALID_SOCKET == sock)
        {
            sock = FreeRTOS_socket(FREERTOS_AF_INET, FREERTOS_SOCK_DGRAM, FREERTOS_IPPROTO_UDP);
        }

        if (FREERTOS_INVALID_SOCKET != sock)
        {
            uint32_t pos = g_sample_last_pos;
            size_t send_len;
            len = snprintf(text, sizeof(text),
                           "SMP-REPORT ph=%lu halt=%lu sec=%lu irq=%lu blkA=%lu wA=%lu wATot=%lu ngA=%lu "
                           "blkB=%lu wB=%lu stBlkB=%lu stWB=%lu stNgB=%lu stAnom=%lu stTo=%lu "
                           "toA=%lu toB=%lu maxwA=%lu maxwB=%lu fAmx=%lu fBmx=%lu sFAmx=%lu sFBmx=%lu "
                           "bClm=%lu bYld=%lu bDef=%lu fin=%lu dBlkB=%lu dWB=%lu rov=%lu aAbt=%lu stAck=%lu stClm=%lu dAck=%lu dClm=%lu last=%04X,%04X,%04X,%04X",
                           (unsigned long) g_sample_phase,
                           (unsigned long) g_sample_halted,
                           (unsigned long) g_sample_sector_count,
                           (unsigned long) g_sample_irq_count,
                           (unsigned long) g_sample_blk_a,
                           (unsigned long) g_sample_words_a,
                           (unsigned long) g_sample_words_a_total,
                           (unsigned long) g_sample_ng_a,
                           (unsigned long) g_sample_blk_b,
                           (unsigned long) g_sample_words_b,
                           (unsigned long) g_sample_st_blk_b,
                           (unsigned long) g_sample_st_words_b,
                           (unsigned long) g_sample_st_ng_b,
                           (unsigned long) g_sample_st_anom,
                           (unsigned long) g_sample_st_to,
                           (unsigned long) g_sample_to_a,
                           (unsigned long) g_sample_to_b,
                           (unsigned long) g_sample_maxw_a,
                           (unsigned long) g_sample_maxw_b,
                           (unsigned long) g_sample_fifo_a_max,
                           (unsigned long) g_sample_fifo_b_max,
                           (unsigned long) g_sample_st_fifo_a_max,
                           (unsigned long) g_sample_st_fifo_b_max,
                           (unsigned long) g_sample_b_claim,
                           (unsigned long) g_sample_b_yield,
                           (unsigned long) g_sample_b_defer,
                           (unsigned long) g_sample_final,
                           (unsigned long) g_sample_b_blk_diff,
                           (unsigned long) g_sample_b_word_diff,
                           (unsigned long) g_sample_st_ring_over,
                           (unsigned long) g_sample_st_offer_abort,
                           (unsigned long) g_sample_st_clear_ack,
                           (unsigned long) g_sample_st_clear_claim,
                           (unsigned long) g_sample_ack_diff,
                           (unsigned long) g_sample_claim_diff,
                           (unsigned int) g_sample_last[(pos + 8U - 4U) % 8U],
                           (unsigned int) g_sample_last[(pos + 8U - 3U) % 8U],
                           (unsigned int) g_sample_last[(pos + 8U - 2U) % 8U],
                           (unsigned int) g_sample_last[(pos + 8U - 1U) % 8U]);
            if (len < 0)
            {
                g_b3_send_ng++;
                vTaskDelay(pdMS_TO_TICKS(5000U));
                continue;
            }
            send_len = ((size_t) len >= sizeof(text)) ? (sizeof(text) - 1U) : (size_t) len;
            sent = FreeRTOS_sendto(sock, text, send_len, 0, &dest, (socklen_t) sizeof(dest));

            if (sent > 0)
            {
                g_b3_send_ok++;
                if (0U != dark)
                {
                    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_03_PIN_08, BSP_IO_LEVEL_HIGH);
                    dark = 0U;
                }
            }
            else if (0 == sent)
            {
                /* ARP resolution deferred this datagram; not a failure. */
                g_b3_send_deferred++;
            }
            else
            {
                g_b3_send_ng++;
                (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_03_PIN_08, BSP_IO_LEVEL_LOW);
                dark = 1U;
                (void) FreeRTOS_closesocket(sock);
                sock = FREERTOS_INVALID_SOCKET;
            }
        }
        else
        {
            g_b3_send_ng++;
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, BSP_IO_PORT_03_PIN_08, BSP_IO_LEVEL_LOW);
            dark = 1U;
        }

        vTaskDelay(pdMS_TO_TICKS(5000U));
    }
}
