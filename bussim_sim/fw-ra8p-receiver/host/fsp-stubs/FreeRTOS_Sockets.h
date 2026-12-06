/* FreeRTOS_Sockets.h -- コンパイル確認用スタブ（実物ではない） */
#ifndef HOST_STUB_FREERTOS_SOCKETS_H
#define HOST_STUB_FREERTOS_SOCKETS_H

#include <stdint.h>
#include <stddef.h>

#include "FreeRTOS.h"

typedef void * Socket_t;
typedef unsigned int socklen_t;

#define FREERTOS_INVALID_SOCKET  ((Socket_t) NULL)
#define FREERTOS_AF_INET         (2)
#define FREERTOS_SOCK_DGRAM      (2)
#define FREERTOS_IPPROTO_UDP     (17)

struct freertos_sockaddr
{
    uint8_t  sin_len;
    uint8_t  sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
};

Socket_t   FreeRTOS_socket(int domain, int type, int protocol);
BaseType_t FreeRTOS_sendto(Socket_t socket, const void * data, size_t len,
                           int flags, const struct freertos_sockaddr * addr,
                           socklen_t addr_len);

#endif /* HOST_STUB_FREERTOS_SOCKETS_H */
