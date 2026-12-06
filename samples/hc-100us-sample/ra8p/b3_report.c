/* Sample report: periodic UDP report from the report thread.
 *
 * Waits for the network-ready flag, then sends one text line with the
 * 100 us exchange statistics to the PC every 5 s. Send results are
 * counted on the board; a failed send (negative return) turns MON2
 * off until a send succeeds again, so the failure side (board vs.
 * outside) is visible on the board itself. A return of 0 is the
 * ARP-deferred case and is counted separately; it is not treated as
 * a failure.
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
    char                     text[256];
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
            hc_snapshot_t snap;
            hc_snapshot(&snap);
            len = snprintf(text, sizeof(text),
                           "HC-REPORT t=%lu halt=%lu sent=%lu ans=%lu miss=%lu over=%lu stray=%lu per_min=%lu per_max=%lu per_avg=%lu lat_min=%lu lat_max=%lu lat_avg=%lu gpt_cnt=%lu gpt_clk=%lu",
                           (unsigned long) snap.seconds,
                           (unsigned long) g_hc_halted,
                           (unsigned long) snap.sent,
                           (unsigned long) snap.ans,
                           (unsigned long) snap.miss,
                           (unsigned long) snap.over,
                           (unsigned long) snap.stray,
                           (unsigned long) snap.per_min,
                           (unsigned long) snap.per_max,
                           (unsigned long) snap.per_avg,
                           (unsigned long) snap.lat_min,
                           (unsigned long) snap.lat_max,
                           (unsigned long) snap.lat_avg,
                           (unsigned long) g_hc_gpt_counts,
                           (unsigned long) g_hc_gpt_clk);
            sent = FreeRTOS_sendto(sock, text, (size_t) len, 0, &dest, (socklen_t) sizeof(dest));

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
