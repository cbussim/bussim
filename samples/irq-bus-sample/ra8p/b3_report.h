/* B3 (stage 04): periodic UDP report from the report thread.
 *
 * The report thread blinks first (B2 chain), then calls b3_report_run(),
 * which waits for the network-ready flag and sends a fixed text line to
 * the PC every 5 s. Send results are counted on the board; a failed send
 * (negative return) turns MON2 off until a send succeeds again, so the
 * failure side (board vs. outside) is visible on the board itself.
 * A return of 0 is the ARP-deferred case and is counted separately;
 * it is not treated as a failure.
 */
#ifndef B3_REPORT_H
#define B3_REPORT_H

#include <stdint.h>

extern volatile uint8_t  g_b3_net_ready;
extern volatile uint32_t g_b3_send_ok;
extern volatile uint32_t g_b3_send_deferred;
extern volatile uint32_t g_b3_send_ng;

void b3_report_run(void);

#endif
