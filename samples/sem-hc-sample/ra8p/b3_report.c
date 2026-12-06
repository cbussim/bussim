/* Combined sample: periodic UDP report from the report thread.
 *
 * Sends the two standalone samples' report lines, unchanged, one
 * after the other every 5 s: SEM-REPORT (semaphore counters) and
 * HC-REPORT (health-check statistics). Keeping both formats as they
 * are keeps the combined run comparable with the two standalone
 * runs.
 *
 * Send results are counted per cycle on the board: a cycle counts
 * as ok when both lines were sent, as deferred when a send returned
 * 0 (the ARP-deferred case, not a failure), and as failed when a
 * send returned a negative value (the socket is then closed and
 * reopened on the next cycle). This report does not touch MON2:
 * MON2 belongs to the semaphore exchange loop.
 *
 * The health check's elapsed-seconds value (g_hc_seconds, the t=
 * field of HC-REPORT) is kept here as report cycles x 5 s; in the
 * standalone sample the reader thread kept it. The difference is
 * under one report cycle.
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
    char                     text[288];
    int                      len;
    BaseType_t               sent_sem;
    BaseType_t               sent_hc;
    uint32_t                 cycles = 0U;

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

            g_hc_seconds = cycles * 5U;
            hc_snapshot(&snap);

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
            sent_sem = FreeRTOS_sendto(sock, text, (size_t) len, 0, &dest, (socklen_t) sizeof(dest));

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
            sent_hc = FreeRTOS_sendto(sock, text, (size_t) len, 0, &dest, (socklen_t) sizeof(dest));

            if ((sent_sem > 0) && (sent_hc > 0))
            {
                g_b3_send_ok++;
            }
            else if ((sent_sem < 0) || (sent_hc < 0))
            {
                g_b3_send_ng++;
                (void) FreeRTOS_closesocket(sock);
                sock = FREERTOS_INVALID_SOCKET;
            }
            else
            {
                /* At least one send was ARP-deferred; not a failure. */
                g_b3_send_deferred++;
            }
        }
        else
        {
            g_b3_send_ng++;
        }

        cycles++;
        vTaskDelay(pdMS_TO_TICKS(5000U));
    }
}
