/**
 * net_codec.h - bounds-checked little-endian serialization for net messages.
 *
 * Every wire format in port/src/net goes through NetWriter / NetReader, so no
 * module hand-indexes byte buffers. Overflowing a writer or reading past the
 * end of a reader never touches memory outside the buffer: the object is
 * marked failed, reads return zero, and the caller checks `failed` once at the
 * end. Floats travel as their raw IEEE-754 bits, so a value decodes
 * bit-identically on every machine (lockstep depends on it).
 */
#ifndef NET_CODEC_H
#define NET_CODEC_H

#include <string.h>
#include <ultra64.h>

typedef struct NetWriter
{
    u8 *data;
    s32 cap;
    s32 len;
    s32 failed;
} NetWriter;

typedef struct NetReader
{
    const u8 *data;
    s32 len;
    s32 pos;
    s32 failed;
} NetReader;

/* ---- writer ---------------------------------------------------------------- */

static inline void netWriterInit(NetWriter *w, u8 *buf, s32 cap)
{
    w->data = buf;
    w->cap = cap;
    w->len = 0;
    w->failed = 0;
}

static inline s32 netWriterReserve(NetWriter *w, s32 n)
{
    if (w->failed || n < 0 || w->len + n > w->cap)
    {
        w->failed = 1;
        return 0;
    }
    return 1;
}

static inline void netWriteU8(NetWriter *w, u8 v)
{
    if (netWriterReserve(w, 1))
    {
        w->data[w->len++] = v;
    }
}

static inline void netWriteU16(NetWriter *w, u16 v)
{
    if (netWriterReserve(w, 2))
    {
        w->data[w->len++] = (u8) v;
        w->data[w->len++] = (u8) (v >> 8);
    }
}

static inline void netWriteU32(NetWriter *w, u32 v)
{
    if (netWriterReserve(w, 4))
    {
        w->data[w->len++] = (u8) v;
        w->data[w->len++] = (u8) (v >> 8);
        w->data[w->len++] = (u8) (v >> 16);
        w->data[w->len++] = (u8) (v >> 24);
    }
}

static inline void netWriteU64(NetWriter *w, u64 v)
{
    netWriteU32(w, (u32) v);
    netWriteU32(w, (u32) (v >> 32));
}

static inline void netWriteF32(NetWriter *w, f32 v)
{
    u32 bits;
    memcpy(&bits, &v, sizeof(bits));
    netWriteU32(w, bits);
}

static inline void netWriteBytes(NetWriter *w, const void *src, s32 n)
{
    if (netWriterReserve(w, n))
    {
        memcpy(w->data + w->len, src, (size_t) n);
        w->len += n;
    }
}

/** A short string: u8 length, then the bytes (no terminator); longer is cut. */
static inline void netWriteString(NetWriter *w, const char *s)
{
    size_t n = (s != NULL) ? strlen(s) : 0;
    if (n > 255)
    {
        n = 255;
    }
    netWriteU8(w, (u8) n);
    netWriteBytes(w, s, (s32) n);
}

/* ---- reader ---------------------------------------------------------------- */

static inline void netReaderInit(NetReader *r, const u8 *buf, s32 len)
{
    r->data = buf;
    r->len = len;
    r->pos = 0;
    r->failed = 0;
}

static inline s32 netReaderRemaining(const NetReader *r)
{
    return r->failed ? 0 : r->len - r->pos;
}

static inline s32 netReaderTake(NetReader *r, s32 n)
{
    if (r->failed || n < 0 || r->pos + n > r->len)
    {
        r->failed = 1;
        return 0;
    }
    return 1;
}

static inline u8 netReadU8(NetReader *r)
{
    return netReaderTake(r, 1) ? r->data[r->pos++] : 0;
}

static inline u16 netReadU16(NetReader *r)
{
    u16 v = 0;
    if (netReaderTake(r, 2))
    {
        v = (u16) (r->data[r->pos] | (r->data[r->pos + 1] << 8));
        r->pos += 2;
    }
    return v;
}

static inline u32 netReadU32(NetReader *r)
{
    u32 v = 0;
    if (netReaderTake(r, 4))
    {
        v = (u32) r->data[r->pos] | ((u32) r->data[r->pos + 1] << 8)
          | ((u32) r->data[r->pos + 2] << 16) | ((u32) r->data[r->pos + 3] << 24);
        r->pos += 4;
    }
    return v;
}

static inline u64 netReadU64(NetReader *r)
{
    const u64 lo = netReadU32(r);
    const u64 hi = netReadU32(r);
    return lo | (hi << 32);
}

static inline f32 netReadF32(NetReader *r)
{
    const u32 bits = netReadU32(r);
    f32 v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static inline void netReadBytes(NetReader *r, void *dst, s32 n)
{
    if (netReaderTake(r, n))
    {
        memcpy(dst, r->data + r->pos, (size_t) n);
        r->pos += n;
    }
}

/** Read a netWriteString string into dst (always terminated, cut to cap - 1). */
static inline void netReadString(NetReader *r, char *dst, s32 cap)
{
    const s32 n = netReadU8(r);
    s32 keep = (n < cap - 1) ? n : cap - 1;

    if (!netReaderTake(r, n))
    {
        dst[0] = '\0';
        return;
    }
    if (keep < 0)
    {
        keep = 0;
    }
    memcpy(dst, r->data + r->pos, (size_t) keep);
    dst[keep] = '\0';
    r->pos += n;
}

#endif /* NET_CODEC_H */
