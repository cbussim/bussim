#include "udp_io.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>

#ifndef UDP_IO_UNIX
#include <arpa/inet.h>
#include <netinet/in.h>

int udp_bind_port(udp_chan_t * c, uint16_t port)
{
    memset(c, 0, sizeof(*c));
    c->fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (c->fd < 0) return -1;
    int one = 1;
    setsockopt(c->fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(port);
    if (bind(c->fd, (struct sockaddr *)&a, sizeof(a)) < 0) return -2;
    return 0;
}

int udp_set_target(udp_chan_t * c, const char * host, uint16_t port,
                   uint16_t reply_port)
{
    if (udp_bind_port(c, reply_port) != 0) return -1;
    struct sockaddr_in * p = (struct sockaddr_in *)&c->peer;
    memset(p, 0, sizeof(*p));
    p->sin_family = AF_INET;
    p->sin_port = htons(port);
    if (inet_pton(AF_INET, host, &p->sin_addr) != 1) return -2;
    c->peer_len = sizeof(*p);
    c->has_peer = 1;
    return 0;
}

#else /* UDP_IO_UNIX：試験用代替。port をパスに対応させる */

#include <sys/un.h>

static void ux_path(char * out, size_t cap, uint16_t port)
{
    snprintf(out, cap, "/tmp/muse-udpio-%u.sock", (unsigned)port);
}

int udp_bind_port(udp_chan_t * c, uint16_t port)
{
    memset(c, 0, sizeof(*c));
    c->fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (c->fd < 0) return -1;
    struct sockaddr_un a;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    ux_path(c->own_path, sizeof(c->own_path), port);
    strncpy(a.sun_path, c->own_path, sizeof(a.sun_path) - 1);
    unlink(c->own_path);
    if (bind(c->fd, (struct sockaddr *)&a, sizeof(a)) < 0) return -2;
    return 0;
}

int udp_set_target(udp_chan_t * c, const char * host, uint16_t port,
                   uint16_t reply_port)
{
    (void)host;
    if (reply_port == 0) reply_port = (uint16_t)(20000 + (getpid() % 20000));
    if (udp_bind_port(c, reply_port) != 0) return -1;
    struct sockaddr_un * p = (struct sockaddr_un *)&c->peer;
    memset(p, 0, sizeof(*p));
    p->sun_family = AF_UNIX;
    ux_path(p->sun_path, sizeof(p->sun_path), port);
    c->peer_len = sizeof(*p);
    c->has_peer = 1;
    return 0;
}
#endif

int udp_send_frame(udp_chan_t * c, const uint8_t * frame, uint32_t len)
{
    if (!c->has_peer) return -1;
    ssize_t n = sendto(c->fd, frame, len, 0,
                       (struct sockaddr *)&c->peer, c->peer_len);
    return n == (ssize_t)len ? 0 : -2;
}

int udp_recv_frame(udp_chan_t * c, uint8_t * buf, uint32_t cap,
                   int timeout_ms)
{
    struct pollfd pfd;
    pfd.fd = c->fd;
    pfd.events = POLLIN;
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr == 0) return 0;
    if (pr < 0) return -1;
    struct sockaddr_storage from;
    socklen_t fl = sizeof(from);
    ssize_t n = recvfrom(c->fd, buf, cap, 0, (struct sockaddr *)&from, &fl);
    if (n < 0) return -2;
    c->peer = from;
    c->peer_len = fl;
    c->has_peer = 1;
    return (int)n;
}

void udp_close(udp_chan_t * c)
{
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
#ifdef UDP_IO_UNIX
    if (c->own_path[0] != '\0') unlink(c->own_path);
#endif
}

uint32_t udp_peer_token(const udp_chan_t * c)
{
    if (!c->has_peer) return 0;
    const uint8_t * p = (const uint8_t *)&c->peer;
    uint32_t h = 2166136261u;               /* FNV-1a */
    for (socklen_t i = 0; i < c->peer_len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h != 0 ? h : 1;
}
