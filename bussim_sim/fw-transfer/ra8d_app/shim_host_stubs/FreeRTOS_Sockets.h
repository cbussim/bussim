/* ホスト試験用スタブ（test_shim_net_state.c 専用）。
 * 型・定数は実 FreeRTOS+TCP V4.2.2 の FreeRTOS_Sockets.h に
 * 合わせた（FREERTOS_INVALID_SOCKET、sockaddr の形、ソケット
 * 属性値）。実装はテストファイル側のモックが担う */
#ifndef INC_FREERTOS_SOCKETS_H
#define INC_FREERTOS_SOCKETS_H
#include "FreeRTOS.h"
#include "task.h"

struct xSOCKET;
typedef struct xSOCKET * Socket_t;
typedef struct xSOCKET const * ConstSocket_t;
#define FREERTOS_INVALID_SOCKET  ((Socket_t) (uintptr_t) ~0U)
#define FREERTOS_AF_INET         (2)
#define FREERTOS_AF_INET4        FREERTOS_AF_INET
#define FREERTOS_SOCK_DGRAM      (2)
#define FREERTOS_IPPROTO_UDP     (17)
#define FREERTOS_SO_RCVTIMEO     (0)
typedef uint32_t socklen_t;
typedef union { uint32_t ulIP_IPv4; } IP_Address_t;
struct freertos_sockaddr
{
    uint8_t      sin_len;
    uint8_t      sin_family;
    uint16_t     sin_port;
    uint32_t     sin_flowinfo;
    IP_Address_t sin_address;
};
Socket_t   FreeRTOS_socket(BaseType_t domain, BaseType_t type,
                           BaseType_t protocol);
BaseType_t FreeRTOS_bind(Socket_t sock,
                         struct freertos_sockaddr const * addr,
                         socklen_t len);
BaseType_t FreeRTOS_setsockopt(Socket_t sock, int32_t level,
                               int32_t optname, const void * value,
                               size_t optlen);
int32_t    FreeRTOS_sendto(Socket_t sock, const void * buf, size_t len,
                           BaseType_t flags,
                           const struct freertos_sockaddr * dest,
                           socklen_t dest_len);
int32_t    FreeRTOS_recvfrom(ConstSocket_t sock, void * buf, size_t len,
                             BaseType_t flags,
                             struct freertos_sockaddr * from,
                             socklen_t * from_len);
#endif
