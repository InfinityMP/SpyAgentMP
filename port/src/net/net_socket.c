/**
 * net_socket.c - UDP sockets over Winsock / BSD sockets (see net_socket.h).
 * Not built for the browser, which has no raw sockets.
 */
#ifndef __EMSCRIPTEN__

#include <stdio.h>
#include <string.h>
#include "net_socket.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET RawSocket;
typedef int SockLen;
#define RAW_INVALID INVALID_SOCKET
#define closeRaw closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int RawSocket;
typedef socklen_t SockLen;
#define RAW_INVALID (-1)
#define closeRaw close
#endif

static s32 platformInit(void)
{
#ifdef _WIN32
    static s32 started;
    if (!started)
    {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        {
            return 0;
        }
        started = 1;
    }
#endif
    return 1;
}

static s32 setNonBlocking(RawSocket raw)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(raw, FIONBIO, &on) == 0;
#else
    const int flags = fcntl(raw, F_GETFL, 0);
    return flags >= 0 && fcntl(raw, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

static void toSockaddr(const NetAddress *a, struct sockaddr_in *sa)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_addr.s_addr = htonl(a->ip);
    sa->sin_port = htons(a->port);
}

s32 netSocketOpen(NetSocket *s, u16 port)
{
    struct sockaddr_in sa;
    SockLen len = sizeof(sa);
    const int on = 1;
    RawSocket raw;

    memset(s, 0, sizeof(*s));
    if (!platformInit())
    {
        return 0;
    }
    raw = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (raw == RAW_INVALID)
    {
        return 0;
    }
    setsockopt(raw, SOL_SOCKET, SO_BROADCAST, (const char *) &on, sizeof(on));

    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);
    if (bind(raw, (struct sockaddr *) &sa, sizeof(sa)) != 0 || !setNonBlocking(raw))
    {
        closeRaw(raw);
        return 0;
    }
    getsockname(raw, (struct sockaddr *) &sa, &len);

    s->handle = (u32) raw;
    s->port = ntohs(sa.sin_port);
    s->open = 1;
    return 1;
}

void netSocketClose(NetSocket *s)
{
    if (s->open)
    {
        closeRaw((RawSocket) s->handle);
    }
    memset(s, 0, sizeof(*s));
}

s32 netSocketSendTo(NetSocket *s, const NetAddress *to, const u8 *data, s32 len)
{
    struct sockaddr_in sa;

    if (!s->open)
    {
        return 0;
    }
    toSockaddr(to, &sa);
    return sendto((RawSocket) s->handle, (const char *) data, len, 0, (struct sockaddr *) &sa, sizeof(sa)) == len;
}

s32 netSocketRecvFrom(NetSocket *s, NetAddress *from, u8 *buf, s32 cap)
{
    struct sockaddr_in sa;
    SockLen len = sizeof(sa);
    int n;

    if (!s->open)
    {
        return -1;
    }
    for (;;)
    {
        n = recvfrom((RawSocket) s->handle, (char *) buf, cap, 0, (struct sockaddr *) &sa, &len);
        if (n >= 0)
        {
            break;
        }
#ifdef _WIN32
        /* an ICMP "port unreachable" from an earlier send surfaces here: skip it */
        if (WSAGetLastError() == WSAECONNRESET)
        {
            continue;
        }
#endif
        return -1;   /* would block, or a real error: nothing to read either way */
    }
    from->ip = ntohl(sa.sin_addr.s_addr);
    from->port = ntohs(sa.sin_port);
    return n;
}

s32 netAddressParse(const char *text, u16 defPort, NetAddress *out)
{
    char host[128];
    const char *colon = strrchr(text, ':');
    struct addrinfo hints, *res = NULL;
    size_t hostLen = (colon != NULL) ? (size_t) (colon - text) : strlen(text);
    int port = defPort;

    if (!platformInit() || hostLen == 0 || hostLen >= sizeof(host))
    {
        return 0;
    }
    memcpy(host, text, hostLen);
    host[hostLen] = '\0';
    if (colon != NULL && (sscanf(colon + 1, "%d", &port) != 1 || port <= 0 || port > 65535))
    {
        return 0;
    }

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || res == NULL)
    {
        return 0;
    }
    out->ip = ntohl(((struct sockaddr_in *) res->ai_addr)->sin_addr.s_addr);
    out->port = (u16) port;
    freeaddrinfo(res);
    return 1;
}

void netAddressFormat(const NetAddress *a, char *out, s32 cap)
{
    snprintf(out, (size_t) cap, "%u.%u.%u.%u:%u", (a->ip >> 24) & 0xFF, (a->ip >> 16) & 0xFF, (a->ip >> 8) & 0xFF,
             a->ip & 0xFF, a->port);
}

s32 netAddressEqual(const NetAddress *a, const NetAddress *b)
{
    return a->ip == b->ip && a->port == b->port;
}

NetAddress netAddressBroadcast(u16 port)
{
    NetAddress a;
    a.ip = 0xFFFFFFFFu;
    a.port = port;
    return a;
}

NetAddress netAddressLoopback(u16 port)
{
    NetAddress a;
    a.ip = 0x7F000001u;
    a.port = port;
    return a;
}

#endif /* !__EMSCRIPTEN__ */
