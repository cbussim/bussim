/* Host-test FreeRTOS+TCP sockets stub. sendto captures the
 * report text (see sockets_stub.c) and reports success. */
#ifndef HOSTTEST_FREERTOS_SOCKETS_H
#define HOSTTEST_FREERTOS_SOCKETS_H

#include "FreeRTOS.h"
#include <stddef.h>

typedef void * Socket_t;
typedef uint32_t socklen_t;

#define FREERTOS_INVALID_SOCKET ((Socket_t) 0)
#define FREERTOS_AF_INET        2
#define FREERTOS_SOCK_DGRAM     2
#define FREERTOS_IPPROTO_UDP    17

struct freertos_sockaddr
{
    uint8_t  sin_len;
    uint8_t  sin_family;
    uint16_t sin_port;
    struct
    {
        uint32_t ulIP_IPv4;
    } sin_address;
};

uint16_t FreeRTOS_htons(uint16_t x);
uint32_t FreeRTOS_inet_addr(const char * p);
Socket_t FreeRTOS_socket(int domain, int type, int protocol);
BaseType_t FreeRTOS_sendto(Socket_t sock, const void * p_data, size_t len,
                           BaseType_t flags, const struct freertos_sockaddr * p_dest,
                           socklen_t dest_len);
BaseType_t FreeRTOS_closesocket(Socket_t sock);

#endif
