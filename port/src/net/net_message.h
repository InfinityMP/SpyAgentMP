/**
 * net_message.h - the message types players exchange (first byte of every
 * payload handed to a transport). One table, so ids never collide between
 * modules. The layout of each message is documented by the module that owns
 * it (the "owner" column).
 *
 * Reliable channel (ordered, guaranteed):
 */
#ifndef NET_MESSAGE_H
#define NET_MESSAGE_H

enum NetMessageType
{
    /*                              owner            direction      */
    NET_MSG_LOBBY_STATE   = 'L', /* net_session.c   host -> all    */
    NET_MSG_READY         = 'R', /* net_session.c   guest -> host  */
    NET_MSG_CHAT          = 'C', /* net_session.c   any -> all     */
    NET_MSG_SETTINGS      = 'S', /* net_session.c   host -> all    */
    NET_MSG_MEMBER_STATE  = 'M', /* net_session.c   any -> all     */
    NET_MSG_NAME          = 'P', /* net_session.c   any -> all     */
    NET_MSG_MATCH_START   = 'G', /* net_match.c     host -> all    */
    NET_MSG_MATCH_END     = 'E', /* net_match.c     any -> all     */
    NET_MSG_FRAMES_RESEND = 'F', /* net_lockstep.c  any -> any     */
    NET_MSG_FRAMES_NACK   = 'N', /* net_lockstep.c  any -> any     */
    NET_MSG_STATE_HASH    = 'K', /* net_desync.c    any -> all     */

    /* Unreliable channel (may drop or reorder; senders add redundancy): */
    NET_MSG_FRAMES        = 'I'  /* net_lockstep.c  any -> all     */
};

#endif /* NET_MESSAGE_H */
