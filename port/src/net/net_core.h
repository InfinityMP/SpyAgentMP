/**
 * net_core.h - owns the active transport and routes what arrives.
 *
 * Once per pump (portNetTick) the core lets the transport run, hands its
 * events to the session, and hands each received message to the module that
 * owns its type (net_message.h). Modules send through netCoreSend, so none of
 * them knows which transport is underneath.
 */
#ifndef NET_CORE_H
#define NET_CORE_H

#include <ultra64.h>
#include "net_codec.h"
#include "net_transport.h"

/** The transport in use (the platform default until netCoreUseTransport). */
const NetTransport *netCoreTransport(void);

/** Switch transports; refused (0) while in a lobby or match. */
s32 netCoreUseTransport(const NetTransport *t);

/** Send a finished message (w->failed messages are dropped, never truncated). */
void netCoreSend(s32 peer, NetChannel ch, const NetWriter *w);

/** Drain the transport: events to the session, messages to their owners. */
void netCoreTick(void);

/** Milliseconds on a monotonic clock (for timeouts; never fed to the game). */
f64 netCoreNowMs(void);

/** Identity of this game binary: only identical builds share a lobby. */
const char *netCoreBuildId(void);

/** "ge: net: ..." on the console log. */
void netLog(const char *fmt, ...);

#endif /* NET_CORE_H */
