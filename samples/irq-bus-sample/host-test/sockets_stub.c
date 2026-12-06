/* FreeRTOS+TCP socket stubs: every send succeeds and the report
 * text is captured so the test main can print the last SMP-REPORT
 * line exactly as the board would have sent it. */
#include "FreeRTOS_Sockets.h"

#include <string.h>

static char s_last_report[1024];
static uint32_t s_send_count = 0;

const char * harness_last_report(void)
{
    return s_last_report;
}

uint32_t harness_report_send_count(void)
{
    return s_send_count;
}

uint16_t FreeRTOS_htons(uint16_t x)
{
    return (uint16_t) (((x & 0xFFU) << 8) | (x >> 8));
}

uint32_t FreeRTOS_inet_addr(const char * p)
{
    (void) p;
    return 0x6401A8C0u;    /* 192.168.1.100, value not interpreted */
}

Socket_t FreeRTOS_socket(int domain, int type, int protocol)
{
    (void) domain;
    (void) type;
    (void) protocol;
    return (Socket_t) (uintptr_t) 1;
}

BaseType_t FreeRTOS_sendto(Socket_t sock, const void * p_data, size_t len,
                           BaseType_t flags, const struct freertos_sockaddr * p_dest,
                           socklen_t dest_len)
{
    size_t n = len;
    (void) sock;
    (void) flags;
    (void) p_dest;
    (void) dest_len;
    if (n >= sizeof(s_last_report))
    {
        n = sizeof(s_last_report) - 1U;
    }
    memcpy(s_last_report, p_data, n);
    s_last_report[n] = '\0';
    s_send_count++;
    return (BaseType_t) len;
}

BaseType_t FreeRTOS_closesocket(Socket_t sock)
{
    (void) sock;
    return 0;
}
