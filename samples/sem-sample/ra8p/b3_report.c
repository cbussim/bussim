/* Semaphore sample: periodic UDP report from the report thread.
 *
 * Same shape as the other samples' reports: wait for the
 * network-ready flag, then send one text line with the counters to
 * the PC every 5 s. Send results are counted on the board; a return
 * of 0 is the ARP-deferred case and is counted separately, not
 * treated as a failure. Unlike the bus sample's report, this one
 * does not touch MON2: in the semaphore sample MON2 belongs to the
 * exchange loop (lit while running, off on a fault).
 *
 * Report line:
 *   SEM-REPORT a=<A exchanges> b=<B exchanges> empty=<empty returns>
 *              ng=<pattern mismatches> fault=<0 or stage>
 *              last=<word at the latest check, hex>
 *              exp=<pattern expected there, hex>
 *              ok=<sends ok> def=<sends deferred> sng=<sends failed>
 *   After a data fault, last/exp hold the mismatching pair.
 */

#include "b3_report.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "FreeRTOS_IP.h"
#include "FreeRTOS_Sockets.h"
#include "hal_data.h"

/* The exchange counters, defined by the semaphore sample header in
 * the reader thread's translation unit. */
extern volatile uint32_t sem_a;
extern volatile uint32_t sem_b;
extern volatile uint32_t sem_empty;
extern volatile uint32_t sem_ng;
extern volatile uint32_t sem_fault;
extern volatile uint16_t sem_last;
extern volatile uint16_t sem_expected;

volatile uint8_t  g_b3_net_ready     = 0U;
volatile uint32_t g_b3_send_ok       = 0U;
volatile uint32_t g_b3_send_deferred = 0U;
volatile uint32_t g_b3_send_ng       = 0U;

void b3_report_run(void)
{
    struct freertos_sockaddr dest;
    Socket_t                 sock = FREERTOS_INVALID_SOCKET;
    char                     text[192];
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
            len = snprintf(text, sizeof(text),
                           "SEM-REPORT a=%lu b=%lu empty=%lu ng=%lu fault=%lu last=%04X exp=%04X ok=%lu def=%lu sng=%lu",
                           (unsigned long) sem_a,
                           (unsigned long) sem_b,
                           (unsigned long) sem_empty,
                           (unsigned long) sem_ng,
                           (unsigned long) sem_fault,
                           (unsigned int) sem_last,
                           (unsigned int) sem_expected,
                           (unsigned long) g_b3_send_ok,
                           (unsigned long) g_b3_send_deferred,
                           (unsigned long) g_b3_send_ng);
            sent = FreeRTOS_sendto(sock, text, (size_t) len, 0, &dest, (socklen_t) sizeof(dest));

            if (sent > 0)
            {
                g_b3_send_ok++;
            }
            else if (0 == sent)
            {
                /* ARP resolution deferred this datagram; not a failure. */
                g_b3_send_deferred++;
            }
            else
            {
                g_b3_send_ng++;
                (void) FreeRTOS_closesocket(sock);
                sock = FREERTOS_INVALID_SOCKET;
            }
        }
        else
        {
            g_b3_send_ng++;
        }

        vTaskDelay(pdMS_TO_TICKS(5000U));
    }
}
