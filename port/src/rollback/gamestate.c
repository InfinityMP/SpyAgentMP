/**
 * gamestate.c - save and restore the whole simulation (see gamestate.h).
 *
 * A snapshot is a header (the segment list) followed by the segments' bytes:
 * the game's .data and .bss blocks, then the used part of each memp pool, each
 * minus the holes a restore must not touch. The pools' own positions live in
 * the game's .bss (memp.c g_mempPools), so they come back with it and match
 * the pool bytes restored after them.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "gamestate.h"
#include <memp.h>

extern MemoryPool g_mempPools[MEMPOOL_COUNT];   /* memp.c */

extern volatile int gsDataBegin, gsDataEnd, gsBssBegin, gsBssEnd;   /* gs_begin.c / gs_end.c */

/* dyn.c: the double-buffered display lists (one may still be on screen) and
 * the cursors into them, which belong to the frame being built, not to the
 * simulation */
extern u8 *g_GfxBuffers[3];
extern u8 *g_VtxBuffers[3];
extern u8 *g_GfxMemPos;
extern u8 g_GfxActiveBufferIndex;
extern s32 g_GfxRequestedDisplayList;
extern void portDynHoles(void (*hole)(void *p, u32 n));
extern void portPlayerRenderHoles(void (*hole)(void *p, u32 n));   /* bondview2.c: the watch and HUD gauges */   /* dyn.c: its own pair of halves */

/* real time, not the simulation: frame pacing's clock reads (frametiming.c)
 * and the HUD slide's last rendered frame (options.c) */
extern u32 copy_of_osgetcount_value_0, copy_of_osgetcount_value_1;
extern unsigned int g_portHudSlideLastFrame;

/* joy.c, linked outside: the playback ring an online match reads its input
 * from (the netcode fills it) */
extern void *portJoySimRing(u32 *size);
/* joy_port.c, linked outside: the shoot chord's tick-to-tick state */
extern void *portJoyPortSimState(u32 *size);

/* holes the game's own files list (objecthandler_2.c, rsp.c, gun.c, image_bank.c, frametiming.c) */
extern void portModelTexPoolHoles(void (*hole)(void *p, u32 n));
extern void portRspHoles(void (*hole)(void *p, u32 n));
extern void portGunSoundHoles(void (*hole)(void *p, u32 n));
extern void portImageBankHoles(void (*hole)(void *p, u32 n));
extern void portFrameTimingHoles(void (*hole)(void *p, u32 n));

#define GS_MAX_SEGS  32
#define GS_MAX_HOLES 48

typedef struct GsSeg
{
    u8 *p;
    u32 n;
} GsSeg;

typedef struct GsHeader
{
    u32 magic;
    u32 count;
    GsSeg seg[GS_MAX_SEGS];
} GsHeader;

#define GS_MAGIC 0x47535331u   /* "GSS1" */

static s32 sHoleCount;
static GsSeg sHoles[GS_MAX_HOLES];

static void addHole(void *p, u32 n)
{
    if (p != NULL && n > 0 && sHoleCount < GS_MAX_HOLES)
    {
        sHoles[sHoleCount].p = (u8 *) p;
        sHoles[sHoleCount].n = n;
        sHoleCount++;
    }
    else if (p != NULL && n > 0)
    {   /* a hole left out is memory a rollback would put back: say so once */
        static s32 told;
        if (!told)
        {
            told = 1;
            printf("ge: gamestate: more than %d holes - raise GS_MAX_HOLES (rollback would restore what it must not)\n",
                   GS_MAX_HOLES);
        }
    }
}

static void findHoles(void)
{
    sHoleCount = 0;
    addHole(&g_GfxMemPos, sizeof(g_GfxMemPos));
    addHole(&g_GfxActiveBufferIndex, sizeof(g_GfxActiveBufferIndex));
    addHole(&g_GfxRequestedDisplayList, sizeof(g_GfxRequestedDisplayList));
    addHole(&copy_of_osgetcount_value_0, sizeof(copy_of_osgetcount_value_0));
    addHole(&copy_of_osgetcount_value_1, sizeof(copy_of_osgetcount_value_1));
    addHole(&g_portHudSlideLastFrame, sizeof(g_portHudSlideLastFrame));
    portModelTexPoolHoles(addHole);
    portRspHoles(addHole);
    portGunSoundHoles(addHole);
    portImageBankHoles(addHole);
    portFrameTimingHoles(addHole);
    /* where the frames are built (online they turn through a ring, dyn.c) */
    addHole(g_GfxBuffers, sizeof(g_GfxBuffers));
    addHole(g_VtxBuffers, sizeof(g_VtxBuffers));
    portDynHoles(addHole);
    portPlayerRenderHoles(addHole);
}

/* [p, p + n) minus the holes, appended to the list */
static void addRange(GsHeader *h, u8 *p, u32 n)
{
    u8 *end = p + n;

    while (p < end && h->count < GS_MAX_SEGS)
    {
        u8 *cut = end;     /* the nearest hole starting inside [p, end) */
        u8 *resume = end;
        s32 i;

        for (i = 0; i < sHoleCount; i++)
        {
            u8 *hs = sHoles[i].p;
            u8 *he = hs + sHoles[i].n;
            if (he > p && hs < cut)
            {
                cut = (hs > p) ? hs : p;
                resume = he;
            }
        }
        if (cut > p)
        {
            h->seg[h->count].p = p;
            h->seg[h->count].n = (u32) (cut - p);
            h->count++;
        }
        p = resume;
    }
}

static void buildSegments(GsHeader *h)
{
    s32 pool;

    findHoles();
    h->magic = GS_MAGIC;
    h->count = 0;
    addRange(h, (u8 *) &gsDataBegin, (u32) ((u8 *) &gsDataEnd - (u8 *) &gsDataBegin));
    addRange(h, (u8 *) &gsBssBegin, (u32) ((u8 *) &gsBssEnd - (u8 *) &gsBssBegin));
    {
        u32 n;
        u8 *ring = (u8 *) portJoySimRing(&n);
        addRange(h, ring, n);
        ring = (u8 *) portJoyPortSimState(&n);
        addRange(h, ring, n);
    }
    for (pool = MEMPOOL_MF; pool < MEMPOOL_COUNT; pool++)
    {
        const MemoryPool *mp = &g_mempPools[pool];
        if (mp->start != NULL && mp->pos > mp->start && mp->pos <= mp->end)
        {
            addRange(h, mp->start, (u32) (mp->pos - mp->start));
        }
    }
}

static u32 payload(const GsHeader *h)
{
    u32 i, total = 0;

    for (i = 0; i < h->count; i++)
    {
        total += h->seg[i].n;
    }
    return total;
}

u32 gsSize(void)
{
    GsHeader h;

    buildSegments(&h);
    return (u32) sizeof(GsHeader) + payload(&h);
}

u32 gsSave(GsSnapshot *snap)
{
    GsHeader h;
    u32 need, i;
    u8 *out;

    buildSegments(&h);
    need = (u32) sizeof(GsHeader) + payload(&h);
    if (snap->cap < need)
    {
        u8 *grown = (u8 *) realloc(snap->buf, need + need / 8);
        if (grown == NULL)
        {
            return 0;
        }
        snap->buf = grown;
        snap->cap = need + need / 8;
    }
    memcpy(snap->buf, &h, sizeof(h));
    out = snap->buf + sizeof(h);
    for (i = 0; i < h.count; i++)
    {
        memcpy(out, h.seg[i].p, h.seg[i].n);
        out += h.seg[i].n;
    }
    snap->len = need;
    return need;
}

s32 gsRestore(const GsSnapshot *snap)
{
    const GsHeader *h;
    const u8 *in;
    u32 i;

    if (snap->buf == NULL || snap->len < sizeof(GsHeader))
    {
        return 0;
    }
    h = (const GsHeader *) snap->buf;
    if (h->magic != GS_MAGIC || h->count > GS_MAX_SEGS || (u32) sizeof(GsHeader) + payload(h) != snap->len)
    {
        return 0;
    }
    in = snap->buf + sizeof(GsHeader);
    for (i = 0; i < h->count; i++)
    {
        memcpy(h->seg[i].p, in, h->seg[i].n);
        in += h->seg[i].n;
    }
    return 1;
}

u32 gsDiff(const GsSnapshot *a, const GsSnapshot *b, s32 max, s32 (*same)(u32 wa, u32 wb))
{
    const GsHeader *ha = (const GsHeader *) a->buf;
    const GsHeader *hb = (const GsHeader *) b->buf;
    const u8 *pa, *pb;
    u32 i, shown = 0, total = 0;

    if (a->buf == NULL || b->buf == NULL || ha->count != hb->count)
    {
        printf("ge: gsdiff: different layouts\n");
        return 0xffffffffu;
    }
    pa = a->buf + sizeof(GsHeader);
    pb = b->buf + sizeof(GsHeader);
    for (i = 0; i < ha->count; i++)
    {
        u32 n = (ha->seg[i].n < hb->seg[i].n) ? ha->seg[i].n : hb->seg[i].n, k = 0;

        if (ha->seg[i].p != hb->seg[i].p || ha->seg[i].n != hb->seg[i].n)
        {
            printf("ge: gsdiff: segment %u moved or resized (%p+%x vs %p+%x)\n", i, (void *) ha->seg[i].p,
                   ha->seg[i].n, (void *) hb->seg[i].p, hb->seg[i].n);
        }
        while (k < n)
        {
            if (pa[k] != pb[k] && same != NULL)
            {   /* the aligned word holding this byte, if it is whole in the segment */
                const u32 ofs = (u32) (((uintptr_t) (ha->seg[i].p + k)) & 3u);
                if (k >= ofs && k - ofs + 4 <= n)
                {
                    u32 wa, wb;
                    memcpy(&wa, pa + k - ofs, 4);
                    memcpy(&wb, pb + k - ofs, 4);
                    if (same(wa, wb))
                    {
                        k = k - ofs + 4;
                        continue;
                    }
                }
            }
            if (pa[k] != pb[k])
            {
                u32 start = k;
                while (k < n && (pa[k] != pb[k] || (k + 16 < n && memcmp(pa + k, pb + k, 16) != 0)))
                {
                    k++;
                }
                total += k - start;
                if ((s32) shown < max)
                {
                    printf("ge: gsdiff: %08x +%u\n", (unsigned) (uintptr_t) (ha->seg[i].p + start), k - start);
                }
                shown++;
            }
            else
            {
                k++;
            }
        }
        pa += ha->seg[i].n;
        pb += hb->seg[i].n;
    }
    printf("ge: gsdiff: %u differing ranges, %u bytes\n", shown, total);
    return total;
}

void gsFree(GsSnapshot *snap)
{
    free(snap->buf);
    snap->buf = NULL;
    snap->cap = 0;
    snap->len = 0;
}

u64 gsHash(void)
{
    GsHeader h;
    u64 x = 0x9E3779B97F4A7C15ull;
    u32 i;

    buildSegments(&h);
    for (i = 0; i < h.count; i++)
    {
        const u8 *p = h.seg[i].p;
        u32 n = h.seg[i].n, k = 0;

        for (; k + 8 <= n; k += 8)
        {
            u64 v;
            memcpy(&v, p + k, 8);
            x = (x ^ v) * 0x100000001B3ull;
            x ^= x >> 29;
        }
        for (; k < n; k++)
        {
            x = (x ^ p[k]) * 0x100000001B3ull;
        }
    }
    return x;
}
