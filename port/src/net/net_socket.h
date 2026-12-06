/**
 * net_socket.h - a non-blocking IPv4 UDP socket, the same on Windows
 * (Winsock) and POSIX. The only file in the netcode that includes a platform
 * networking header is net_socket.c.
 */
#ifndef NET_SOCKET_H
#define NET_SOCKET_H

#include <ultra64.h>

typedef struct NetAddress
{
    u32 ip;     /* host byte order */
    u16 port;
} NetAddress;

typedef struct NetSocket
{
    s32 open;
    u32 handle;   /* SOCKET / int, stored opaquely */
    u16 port;     /* the bound local port */
} NetSocket;

/** Bind to `port` on every interface (0 = any free port); broadcast enabled. */
s32  netSocketOpen(NetSocket *s, u16 port);
void netSocketClose(NetSocket *s);

s32  netSocketSendTo(NetSocket *s, const NetAddress *to, const u8 *data, s32 len);

/** Next datagram: its length, or -1 when none is waiting. */
s32  netSocketRecvFrom(NetSocket *s, NetAddress *from, u8 *buf, s32 cap);

/** "192.168.1.20", "192.168.1.20:27077" or a host name; port defaults to defPort. */
s32  netAddressParse(const char *text, u16 defPort, NetAddress *out);
void netAddressFormat(const NetAddress *a, char *out, s32 cap);   /* "a.b.c.d:port" */
s32  netAddressEqual(const NetAddress *a, const NetAddress *b);

NetAddress netAddressBroadcast(u16 port);   /* 255.255.255.255 */
NetAddress netAddressLoopback(u16 port);    /* 127.0.0.1 */

#endif /* NET_SOCKET_H */
