/**
 * PC-port synthesized linker-segment symbols.
 *
 * On N64 these are ld-script exports (see build/u/ge007.u.map): *SegmentStart/
 * *SegmentEnd are VMAs, *SegmentRom* are cart offsets. On PC romCopy() is a
 * memcpy through the PI shim, so every Rom* symbol must be REAL READABLE
 * HOST MEMORY of sufficient size, and every Start/End pair must subtract to
 * the size its consumer expects. Pairs consumed by subtraction are emitted
 * from single top-level asm blocks — C gives no layout guarantee between
 * separate objects, and a wrong (even negative) difference would feed
 * mempAllocBytesInBank/romCopy directly. ELF/GAS syntax, matching the
 * WSL/clang-i686 build route in docs/port/phase2-decisions.md (gotcha 8);
 * these blocks need porting if the build ever targets PE/COFF.
 *
 * Sizes are the REAL N64 segment sizes from build/u/ge007.u.map (line refs
 * below) wherever a consumer writes into a buffer it allocates from the
 * difference — several loaders write at fixed offsets regardless of size
 * (fonts: 94 fontchar fixups; anim table: pointer fixups at real offsets),
 * so undersized backing would corrupt the heap even though the copies
 * themselves are zeros.
 *
 * Per-symbol consumer table:
 *  _bssSegmentEnd            boss.c:217  base of the general heap
 *  _codeSegmentRomStart      init.c:129  inflate_code_size = inflate-code
 *  _inflateSegmentRomStart   init.c:129/boot getters (n64_stubs.c)
 *  _alt_startSegmentRomStart/Start  init.c:132 DMA (branch never taken)
 *  _Globalimagetable*        image_bank.c:172/176 size + romCopy source
 *  _animation_entriesSegmentRomStart  initanitable.c:249 fixup base
 *  _animation_data*          initanitable.c:261/265 size + copy
 *  _fontdlSegmentRom*        lv.c:251/254 size + copy
 *  _fontbankgothic*, _fontzurichbold*  textrelated.c:111-126
 *  _rarewarelogo*            title.c:380 size + copy
 *  _efontchardata/_jfontchardata RomStart  language.c:334/345 JPN glyphs
 *  port_imagesSegmentRomStart  image.c texLoad texture blob base (POINTER, see below)
 *  port_sfxctl/sfxtbl/instrumentsctl/instrumentstbl/musicsampletbl SegmentRomStart
 *                            music.c musicSeqPlayerInit audio banks + seq table (POINTERS)
 *
 * ROM LOADING (docs/port/romdata.md): the images and
 * music segments are no longer arrays but POINTER VARIABLES (port_*) that
 * start out at the compiled-in blobs and are repointed at the user's ROM by
 * portRomdataSegsApply() when romdata.c has one. Their consumers (image.c,
 * music.c) keep the vanilla `&_xxxSegmentRomStart` spelling through a
 * `#define _xxx (*port_xxx)` in their PC arm, so `&_xxx` yields the pointer
 * value. The blobs exist only under GE_ROMDATA_FALLBACK (CMake option,
 * default ON = GE_ROMDATA=0 still runs); OFF drops them from the exe and
 * the ROM becomes mandatory.
 */
#include <ultra64.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "asmsym.h" /* ASM_SYM: COFF `_` prefix on Windows, bare on ELF */
#include "asmsect.h" /* ASM_SECT_*: the same blocks on ELF, PE-COFF and wasm */
#include "romdata.h" /* romdataSeg: the ROM-resident copies */

/* port_console.c: same output as the fprintf(stderr, ...) this replaced,
 * plus a silent copy in the tilde console's history. */
extern void portConLogf(const char *fmt, ...);

/* ---- general heap base (boss.c:217) ------------------------------------ */
/**
 * boss.c: start = PHYS_TO_K0(osVirtualToPhysical(&_bssSegmentEnd));
 *         mempCheckMemflagTokens(start, tlbmanageGetTlbAllocatedBlock()-start)
 * On N64 this was "end of .bss to top-of-RAM". Providing an 8 MB arena
 * makes the symbol a real writable region of Expansion-Pak scale.
 * KNOWN PENDING (memory-layout track, flagged in n64_stubs.c's
 * tlbmanageGetTlbAllocatedBlock note): the heap SIZE subtraction spans two
 * unrelated PC objects, and PHYS_TO_K0 (R4300.h:58) ORs 0x80000000 into
 * the pointer — boss.c:217-218 cannot work as-is on PC regardless of what
 * this symbol is. The arena is the correct link-level answer; runtime
 * heap wiring is explicitly not solved here.
 */
u8 _bssSegmentEnd[0x800000];

/* ---- boot-chain segments (init.c mainproc — never called on PC) -------- */
/**
 * port/src/main.c replaces the N64 boot chain, so init.c:129-132 is dead
 * code that only needs to LINK — but keep its arithmetic harmless anyway:
 * inflate-code = 16, far below MAXCODESIZE (0xFFFB0), so the
 * osPiRawStartDma branch that would use _alt_start* can never be taken.
 */
__asm__(
    ASM_SECT_BSS("port_bootsegs")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_codeSegmentRomStart") "\n"
    ASM_SYM("_codeSegmentRomStart") ":\n"
    "    .space 16\n"
    ASM_SIZE("_codeSegmentRomStart", "16")
    "    .globl " ASM_SYM("_inflateSegmentRomStart") "\n"
    ASM_SYM("_inflateSegmentRomStart") ":\n"
    "    .space 16\n"
    ASM_SIZE("_inflateSegmentRomStart", "16")
    ASM_SECT_END
);

u8 _alt_startSegmentRomStart[16]; /* DMA source of the never-taken branch */
u8 _alt_startSegmentStart[16];    /* DMA dest of the never-taken branch */

/* ---- global image table (image_bank.c texReset) ------------------------ */
/**
 * Size 0x1400 (map:6610-6666, VMA 0x02000000..0x02001400). texReset
 * allocates size+0x1000, romCopy's the Rom image, then parses 17
 * embedded texture-load display lists via
 *     texLoadFromDisplayList(globalbank_rdram_offset + &globalDL_0xXXX)
 * where globalbank_rdram_offset = pool + 0xFE000000. The globalDL_* are
 * ABSOLUTE 0x02xxxxxx symbols (port/src/ucode_dl_stubs.c), so the u32 sum
 * wraps to pool+offset — i.e. the parser reads THIS image's copy at each
 * DL offset. The Rom backing therefore carries a G_ENDDL opcode byte
 * (0xB8, F3DEX byte 0 in the N64 byte order the byte-wise parser at
 * image.c:2321 expects) at each of the 17 DL offsets, terminating every
 * parse immediately: texReset completes with zero textures loaded.
 * Offsets: 0x000, then 0x078 + n*0xA8 (matches map:6617-6633).
 */
__asm__(
    ASM_SECT_BSS("port_globalimagetable")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_GlobalimagetableSegmentStart") "\n"
    ASM_SYM("_GlobalimagetableSegmentStart") ":\n"
    "    .space 0x1400\n"
    ASM_SIZE("_GlobalimagetableSegmentStart", "0x1400")
    "    .globl " ASM_SYM("_GlobalimagetableSegmentEnd") "\n"
    ASM_SYM("_GlobalimagetableSegmentEnd") ":\n"
    "    .space 16\n"
    ASM_SIZE("_GlobalimagetableSegmentEnd", "16")
    ASM_SECT_END
);

__asm__(
    ASM_SECT_DATA("port_globalimagetablerom")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_GlobalimagetableSegmentRomStart") "\n"
    ASM_SYM("_GlobalimagetableSegmentRomStart") ":\n"
    "    .byte 0xB8\n"           /* G_ENDDL @ 0x000 (globalDL_0x000) */
    "    .space 0x77\n"
    "    .rept 16\n"             /* G_ENDDL @ 0x078,0x120,...,0xA50 */
    "    .byte 0xB8\n"
    "    .space 0xA7\n"
    "    .endr\n"
    "    .space 0x908\n"         /* pad to 0x1400 */
    ASM_SIZE("_GlobalimagetableSegmentRomStart", "0x1400")
    ASM_SECT_END
);

/* ---- animation segments (initanitable.c) ------------------------------- */
/**
 * animation_data: size 0xE7E0 (map:6608). alloc_load_expand_ani_table
 * allocates exactly End-Start, copies the Rom image into it, then
 * expand_ani_table_entries WRITES pointer fixups at offsets taken from the
 * (asset-lane) animation tables — real size keeps every fixup inside the
 * allocation. Content zeros: an anim "entry" of zeros fixes up to
 * pointers at the table base; consumed only by the animation player.
 *
 * animation_entries RomStart: base address added to stored ROM offsets
 * (initanitable.c:249) that the anim streamer later romCopy's from.
 * Full real ROM span 0x169EC0 (map:6425) of zeros keeps every such read
 * in bounds. HONEST LIMIT: the anim bit-stream decoder running on zeroed
 * frames is compile-verified only; the ANIM_DATA compile-in wave
 * (phase2-decisions.md D9) replaces this path with real data.
 */
__asm__(
    ASM_SECT_BSS("port_animationdata")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_animation_dataSegmentStart") "\n"
    ASM_SYM("_animation_dataSegmentStart") ":\n"
    "    .space 0xE7E0\n"
    ASM_SIZE("_animation_dataSegmentStart", "0xE7E0")
    "    .globl " ASM_SYM("_animation_dataSegmentEnd") "\n"
    ASM_SYM("_animation_dataSegmentEnd") ":\n"
    "    .space 16\n"
    ASM_SIZE("_animation_dataSegmentEnd", "16")
    ASM_SECT_END
);

u8 _animation_dataSegmentRomStart[0xE7E0];
u8 _animation_entriesSegmentRomStart[0x169EC0];

/* ---- fonts (textrelated.c load_font_tables, lv.c lvInit) --------------- */
/**
 * Real sizes are load-bearing: load_font_tables allocates End-Start and
 * then unconditionally fixes up chars[0..93].pixeldata inside the copy —
 * struct font is 0xB74 bytes (bondtypes.h:4211), so anything smaller than
 * the real segment (gothic 0x24B0 map:6766, zurichbold 0x3540 map:6778)
 * would write past the allocation. Zeroed glyph data renders nothing —
 * fine under the null renderer.
 * fontdl: 0xC0 (map:5686), copied by lvInit into ptr_font_DL; content is
 * RDP-only (never software-parsed), zeros are fine.
 */
__asm__(
    ASM_SECT_BSS("port_fonts")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_fontbankgothicSegmentStart") "\n"
    ASM_SYM("_fontbankgothicSegmentStart") ":\n"
    "    .space 0x24B0\n"
    ASM_SIZE("_fontbankgothicSegmentStart", "0x24B0")
    "    .globl " ASM_SYM("_fontbankgothicSegmentEnd") "\n"
    ASM_SYM("_fontbankgothicSegmentEnd") ":\n"
    "    .space 16\n"
    ASM_SIZE("_fontbankgothicSegmentEnd", "16")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_fontzurichboldSegmentStart") "\n"
    ASM_SYM("_fontzurichboldSegmentStart") ":\n"
    "    .space 0x3540\n"
    ASM_SIZE("_fontzurichboldSegmentStart", "0x3540")
    "    .globl " ASM_SYM("_fontzurichboldSegmentEnd") "\n"
    ASM_SYM("_fontzurichboldSegmentEnd") ":\n"
    "    .space 16\n"
    ASM_SIZE("_fontzurichboldSegmentEnd", "16")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_fontdlSegmentRomStart") "\n"
    ASM_SYM("_fontdlSegmentRomStart") ":\n"
    "    .space 0xC0\n"
    ASM_SIZE("_fontdlSegmentRomStart", "0xC0")
    "    .globl " ASM_SYM("_fontdlSegmentRomEnd") "\n"
    ASM_SYM("_fontdlSegmentRomEnd") ":\n"
    "    .space 16\n"
    ASM_SIZE("_fontdlSegmentRomEnd", "16")
    ASM_SECT_END
);

u8 _fontbankgothicSegmentRomStart[0x24B0];
u8 _fontzurichboldSegmentRomStart[0x3540];

/**
 * TEXT WAVE: compose the two Latin font segment images from the typed
 * asset arrays (assets/font/*.c). Original segment layout, verified to
 * pack byte-exact (gothic: 676+2256+6460 == 0x24B0):
 *   [ s32 kerning[13*13] ][ struct fontchar chars[94] ][ glyph bytes ]
 * The kerning + chartable values are NATIVE (typed C; load_font_tables
 * promotes each char's pixeldata offset by the copy base). The glyph
 * region is a u32-carried BIG-ENDIAN byte blob (12-byte 0xB8-marker
 * headers, same convention as the inline model textures) rendered as
 * G_IM_FMT_I 8-bit = a BYTE format, so it gets the full word swap.
 * fontZurichBold's kerning table was never extracted from ROM (its .c
 * has no kerning array); zeros = no kerning adjustments, spacing runs
 * marginally looser until it is - honest limit, revisit if visible.
 * Called once from load_font_tables' PC arm.
 */
#define PORT_FONT_NATIVE_WORDS (169 + 94 * 6) /* kerning + fontchar table: every field is a 32-bit int */
#define PORT_FONTDL_SIZE 0xC0
#define PORT_JFONT_SIZE 0xB700
#define PORT_EFONT_SIZE 0x1A80

#ifdef GE_ROMDATA_FALLBACK
/* builds the font segments from the compiled-in data into caller buffers
 * (the segment arrays or probe scratch); see the comment above for the layout */
static void portFontComposeCompiled(u8 *gothic, u8 *zurich, u8 *fontdl)
{
    extern u32 fontBankGothic_kerning[];       /* 169 words            */
    extern u32 fontBankGothic_fontchartable[]; /* 94 * 6 words         */
    extern u32 fontBankGothic_fontbytes[];     /* 1615 words           */
    extern u32 fontZurichBold_fontchartable[]; /* 94 * 6 words         */
    extern u32 fontZurichBold_fontbytes[];     /* 2675 words           */
    u32 *dst;
    u32 w;

    dst = (u32 *) gothic;
    for (w = 0; w < 169; w++) {
        dst[w] = fontBankGothic_kerning[w];
    }
    for (w = 0; w < 94 * 6; w++) {
        dst[169 + w] = fontBankGothic_fontchartable[w];
    }
    for (w = 0; w < 1615; w++) {
        u32 v = fontBankGothic_fontbytes[w];

        dst[169 + 94 * 6 + w] = (v >> 24) | ((v >> 8) & 0xFF00u) |
                                ((v & 0xFF00u) << 8) | (v << 24);
    }

    dst = (u32 *) zurich;
    /* kerning[0..168] stays zero (see note above) */
    for (w = 0; w < 94 * 6; w++) {
        dst[169 + w] = fontZurichBold_fontchartable[w];
    }
    for (w = 0; w < 2675; w++) {
        u32 v = fontZurichBold_fontbytes[w];

        dst[169 + 94 * 6 + w] = (v >> 24) | ((v >> 8) & 0xFF00u) |
                                ((v & 0xFF00u) << 8) | (v << 24);
    }

    /* Build fontdl from the native Gfx assets, packed in their N64 layout
     * order, because HUD commands call its DLs through the segment base
     * (lv.c:677). A zeroed segment makes the renderer run off the end into
     * other data and hit an unknown opcode. */
    {
        extern Gfx dlBasicGeometry[4];
        extern Gfx dlZBufferGeometry[4];
        extern Gfx dlFastPipelineSetup[15];
        Gfx *fd = (Gfx *) fontdl;

        for (w = 0; w < 4; w++) {
            fd[w] = dlBasicGeometry[w];
        }
        for (w = 0; w < 4; w++) {
            fd[4 + w] = dlZBufferGeometry[w];
        }
        for (w = 0; w < 15; w++) {
            fd[8 + w] = dlFastPipelineSetup[w];
        }
    }
}

/* ROM-derived vs compiled, both in the host layout the game reads */
static void portFontProbe(const char *name, const u8 *rom, const u8 *built, u32 size, u32 kerningbytes)
{
    u32 i;
    for (i = 0; i < size && rom[i] == built[i]; i++) {
    }
    if (i == size) {
        portConLogf("ge: romdata: seg %-18s ROM-derived image identical to the compiled-in one (%u)\n", name, size);
    } else if (kerningbytes != 0 && i < kerningbytes && memcmp(rom + kerningbytes, built + kerningbytes, size - kerningbytes) == 0) {
        portConLogf("ge: romdata: seg %-18s ROM-derived image identical past the kerning table; kerning DIFFERS from byte %u (the compiled copy never had it - the ROM's is now used)\n",
                name, i);
    } else {
        portConLogf("ge: romdata: seg %-18s ROM-derived image DIFFERS from the compiled-in one at byte %u of %u (a mod - expected - or a relocated segment)\n",
                name, i, size);
    }
}
#endif

/* a BE ROM span -> the host layout: the first `nativewords` u32 become
 * native (kerning + the all-s32 fontchar table; every Gfx word of fontdl),
 * the rest (glyph bytes, a BYTE format) stays as it is */
static void portFontFromRom(u8 *dst, const u8 *rom, u32 size, u32 nativewords)
{
    u32 w;
    memcpy(dst, rom, size);
    for (w = 0; w < nativewords; w++) {
        u32 v = ((u32) rom[w * 4] << 24) | ((u32) rom[w * 4 + 1] << 16) | ((u32) rom[w * 4 + 2] << 8) | rom[w * 4 + 3];
        memcpy(dst + w * 4, &v, 4);
    }
}

void portFontBuildSegments(void)
{
    extern u8 _fontdlSegmentRomStart[];
    extern u8 _jfontchardataSegmentRomStart[];
    extern u8 _efontchardataSegmentRomStart[];
    u32 gsz = 0, zsz = 0, dsz = 0, jsz = 0, esz = 0;
    const u8 *g = romdataSeg("fontbankgothic", &gsz);
    const u8 *z = romdataSeg("fontzurichbold", &zsz);
    const u8 *d = romdataSeg("fontdl", &dsz);
    const u8 *j = romdataSeg("jfontchardata", &jsz);
    const u8 *e = romdataSeg("efontchardata", &esz);

    /* Load the five font segments from the ROM: the Latin fonts' kerning and
     * fontchar tables and the fontdl Gfx words get word-swapped. Glyph bytes
     * and the Japanese glyph banks are raw bytes and are copied as-is. */
    if (g != NULL && z != NULL && d != NULL && gsz == 0x24B0 && zsz == 0x3540 && dsz == PORT_FONTDL_SIZE) {
#ifdef GE_ROMDATA_FALLBACK
        {
            static u8 gothic[0x24B0], zurich[0x3540], fontdl[PORT_FONTDL_SIZE];
            portFontComposeCompiled(gothic, zurich, fontdl);
            portFontFromRom(_fontbankgothicSegmentRomStart, g, gsz, PORT_FONT_NATIVE_WORDS);
            portFontFromRom(_fontzurichboldSegmentRomStart, z, zsz, PORT_FONT_NATIVE_WORDS);
            portFontFromRom(_fontdlSegmentRomStart, d, dsz, PORT_FONTDL_SIZE / 4);
            portFontProbe("fontbankgothic", _fontbankgothicSegmentRomStart, gothic, gsz, 169 * 4);
            portFontProbe("fontzurichbold", _fontzurichboldSegmentRomStart, zurich, zsz, 169 * 4);
            portFontProbe("fontdl", _fontdlSegmentRomStart, fontdl, dsz, 0);
            /* GE_ROMFONT_KERNING=0: zero ZurichBold's kerning again, as the
             * compiled copy had it (a debug A/B switch for pixel diffs) */
            {
                const char *k = getenv("GE_ROMFONT_KERNING");
                if (k != NULL && k[0] == '0') {
                    memset(_fontzurichboldSegmentRomStart, 0, 169 * 4);
                    portConLogf("ge: romdata: GE_ROMFONT_KERNING=0: ZurichBold kerning zeroed (A/B)\n");
                }
            }
        }
#else
        portFontFromRom(_fontbankgothicSegmentRomStart, g, gsz, PORT_FONT_NATIVE_WORDS);
        portFontFromRom(_fontzurichboldSegmentRomStart, z, zsz, PORT_FONT_NATIVE_WORDS);
        portFontFromRom(_fontdlSegmentRomStart, d, dsz, PORT_FONTDL_SIZE / 4);
        portConLogf("ge: romdata: seg fonts (gothic, zurichbold, fontdl) -> ROM\n");
#endif
        if (j != NULL && jsz == PORT_JFONT_SIZE && e != NULL && esz == PORT_EFONT_SIZE) {
            memcpy(_jfontchardataSegmentRomStart, j, jsz);
            memcpy(_efontchardataSegmentRomStart, e, esz);
            portConLogf("ge: romdata: seg jfontchardata/efontchardata -> ROM (JPN glyphs, %u + %u bytes; were zeros)\n", jsz, esz);
        }
        return;
    }
#ifdef GE_ROMDATA_FALLBACK
    if (g != NULL || z != NULL || d != NULL) {
        portConLogf("ge: romdata: font segments unusable (sizes %u/%u/%u) - compiled-in copies\n", gsz, zsz, dsz);
    }
    portFontComposeCompiled(_fontbankgothicSegmentRomStart, _fontzurichboldSegmentRomStart, _fontdlSegmentRomStart);
#else
    portConLogf("ge: romdata: no font segments in the ROM and no compiled-in copies (GE_ROMDATA_FALLBACK=OFF) - exiting\n");
    exit(3);
#endif
}

/* ---- rareware logo (title.c:380) --------------------------------------- */
/**
 * Size 0x67F0 (map:6721). On N64, title.c copies the segment into a caller
 * buffer (virtualaddress), installs it as segment 2 and draws the segment
 * words 0x020043E8 / 0x020044B0 / 0x02004758 with two textures at
 * 0x02004FE8 / 0x02005FF0. The port does the same: these symbols only size
 * and source that copy (the copy itself is vestigial, zeros), then
 * portRarewareLogoLoad() below fills the buffer from the player's ROM and
 * converts it to host byte order. fast3d resolves the 0x02xxxxxx words
 * through segment 2, exactly as the RSP did.
 */
__asm__(
    ASM_SECT_BSS("port_rarewarelogo")
    ASM_ALIGN16
    "    .globl " ASM_SYM("_rarewarelogoSegmentStart") "\n"
    ASM_SYM("_rarewarelogoSegmentStart") ":\n"
    "    .space 0x67F0\n"
    ASM_SIZE("_rarewarelogoSegmentStart", "0x67F0")
    "    .globl " ASM_SYM("_rarewarelogoSegmentEnd") "\n"
    ASM_SYM("_rarewarelogoSegmentEnd") ":\n"
    "    .space 64\n"             /* ALIGN64 slack for the copy length */
    ASM_SIZE("_rarewarelogoSegmentEnd", "64")
    ASM_SECT_END
);

u8 _rarewarelogoSegmentRomStart[0x6800]; /* 0x67F0 rounded to ALIGN64 */

/*
 * The segment's layout (from the decompiled rarewarelogo data; the ROM holds
 * it big-endian, uncompressed, at 0x29E560). Every byte belongs to exactly one
 * range, so the table tiles 0..0x67F0 with no gaps - checked at load.
 */
#define RARELOGO_SIZE 0x67F0u
enum rarelogo_kind {
    RL_BYTES, /* u8 colours: as in ROM */
    RL_DL,    /* Gfx: two BE u32 words per command */
    RL_TEXMIP,/* RGBA16 mip chain (64x32 .. 8x4 rows), TMEM-interleaved rows */
    RL_TEX,   /* RGBA16, linear */
    RL_VTX    /* Vtx: 6 BE u16, then 4 colour bytes */
};
static const struct { u32 start, end; u8 kind; } kRareLogoRanges[] = {
    { 0x0000, 0x0018, RL_BYTES  }, /* rgba0000..rgba0014 */
    { 0x0018, 0x0020, RL_DL     }, /* end-DL */
    { 0x0020, 0x0AD8, RL_TEXMIP }, /* "RAre"  */
    { 0x0AD8, 0x0AE0, RL_DL     },
    { 0x0AE0, 0x1598, RL_TEXMIP }, /* "raRE"  */
    { 0x1598, 0x15A0, RL_DL     },
    { 0x15A0, 0x2058, RL_TEXMIP }, /* "WAre"  */
    { 0x2058, 0x2060, RL_DL     },
    { 0x2060, 0x2B18, RL_TEXMIP }, /* "waRE"  */
    { 0x2B18, 0x43E8, RL_VTX    }, /* 397 vertices */
    { 0x43E8, 0x4FE0, RL_DL     }, /* 0x43E8 badge, 0x44B0 RAREWARE text, 0x4758 badge 2 */
    { 0x4FE0, 0x4FE8, RL_DL     },
    { 0x4FE8, 0x5FE8, RL_TEX    }, /* badge texture 1, 32x32 */
    { 0x5FE8, 0x5FF0, RL_DL     },
    { 0x5FF0, 0x67F0, RL_TEX    }, /* badge texture 2 */
};
#define RARELOGO_NRANGES (sizeof(kRareLogoRanges) / sizeof(kRareLogoRanges[0]))

static int rareLogoKindAt(u32 off)
{
    u32 i;
    for (i = 0; i < RARELOGO_NRANGES; i++) {
        if (off >= kRareLogoRanges[i].start && off < kRareLogoRanges[i].end) {
            return kRareLogoRanges[i].kind;
        }
    }
    return -1;
}

static u32 rareLogoBe32(const u8 *p)
{
    return ((u32) p[0] << 24) | ((u32) p[1] << 16) | ((u32) p[2] << 8) | (u32) p[3];
}

/**
 * Fill the title screen's logo buffer from the player's ROM and convert it in
 * place to host byte order. Called by title.c every time the intro sets the
 * logo up (the buffer is fresh each time). A wrong range in the table above
 * shows up as "MISMATCH" lines and a nonzero count in the summary line.
 */
void portRarewareLogoLoad(u8 *dst)
{
    u32 size = 0, i, o;
    u32 ndl = 0, nref = 0, bad = 0;
    const u8 *rom = romdataSeg("rarewarelogo", &size);

    if (rom == NULL || size != RARELOGO_SIZE) {
        portConLogf("ge: romdata: rarewarelogo %s (size 0x%X, want 0x%X) - logo stays black\n",
                rom == NULL ? "NOT in this ROM" : "has the WRONG SIZE", size, RARELOGO_SIZE);
        return;
    }
    for (i = 0, o = 0; i < RARELOGO_NRANGES; i++) { /* the table must tile the segment */
        if (kRareLogoRanges[i].start != o) {
            portConLogf("ge: romdata: rarewarelogo range table gap/overlap at 0x%X\n", o);
            bad++;
        }
        o = kRareLogoRanges[i].end;
    }
    if (o != RARELOGO_SIZE) {
        portConLogf("ge: romdata: rarewarelogo range table ends at 0x%X, want 0x%X\n", o, RARELOGO_SIZE);
        bad++;
    }
    memcpy(dst, rom, RARELOGO_SIZE);

    for (i = 0; i < RARELOGO_NRANGES; i++) {
        u8 *p = dst + kRareLogoRanges[i].start;
        u8 *end = dst + kRareLogoRanges[i].end;
        u8 t;

        switch (kRareLogoRanges[i].kind) {
        case RL_DL:
            /* Check every address operand against the table BEFORE swapping:
             * G_VTX (0x04) must land in vertices, G_SETTIMG (0xFD) on a texture,
             * G_DL (0x06) on a list; and each range must end with G_ENDDL (0xB8). */
            for (; p < end; p += 8) {
                u8 op = p[0];
                u32 w1 = rareLogoBe32(p + 4);
                int want = op == 0x04 ? RL_VTX : op == 0x06 ? RL_DL : op == 0xFD ? RL_TEXMIP : -1;
                ndl++;
                if (want >= 0) {
                    int got = rareLogoKindAt(w1 & 0x00FFFFFFu);
                    nref++;
                    if ((w1 >> 24) != 0x02 || (got != want && !(want == RL_TEXMIP && got == RL_TEX))) {
                        portConLogf("ge: romdata: rarewarelogo MISMATCH: op %02X at 0x%X -> 0x%08X (kind %d, want %d)\n",
                                op, (u32) (p - dst), w1, got, want);
                        bad++;
                    }
                }
                if (p + 8 == end && op != 0xB8) {
                    portConLogf("ge: romdata: rarewarelogo MISMATCH: DL range ending 0x%X has no ENDDL (op %02X)\n",
                            kRareLogoRanges[i].end, op);
                    bad++;
                }
                t = p[0]; p[0] = p[3]; p[3] = t; t = p[1]; p[1] = p[2]; p[2] = t;
                t = p[4]; p[4] = p[7]; p[7] = t; t = p[5]; p[5] = p[6]; p[6] = t;
            }
            break;
        case RL_VTX:
            for (; p < end; p += 16) {
                u32 k;
                for (k = 0; k < 12; k += 2) {
                    t = p[k]; p[k] = p[k + 1]; p[k + 1] = t;
                }
            }
            break;
        case RL_TEX:
        case RL_TEXMIP:
            /* fast3d reads 16-bit texels as native u16s */
            for (; p < end; p += 2) {
                t = p[0]; p[0] = p[1]; p[1] = t;
            }
            if (kRareLogoRanges[i].kind == RL_TEXMIP) {
                /* The RAREWARE text mip chains are stored with each odd row's
                 * 4-byte pairs pre-swapped for the N64 TMEM (loaded with
                 * dxt=0), and fast3d samples linearly, so swap them back per
                 * mip level. The badge textures use a real dxt: already linear. */
                static const struct { u32 off; u32 rowbytes; u32 rows; } lvl[] = {
                    { 0,    64, 32 },
                    { 2048, 32, 16 },
                    { 2560, 16, 8 },
                    { 2688, 8,  4 },
                };
                u32 L, r, g;
                u8 *tex = dst + kRareLogoRanges[i].start;
                for (L = 0; L < sizeof(lvl) / sizeof(lvl[0]); L++) {
                    for (r = 1; r < lvl[L].rows; r += 2) {
                        u32 *row = (u32 *) (tex + lvl[L].off + r * lvl[L].rowbytes);
                        for (g = 0; g + 1 < lvl[L].rowbytes / 4; g += 2) {
                            u32 a = row[g];
                            row[g] = row[g + 1];
                            row[g + 1] = a;
                        }
                    }
                }
            }
            break;
        default: /* RL_BYTES */
            break;
        }
    }
    portConLogf("ge: romdata: rarewarelogo from the ROM: %u DL commands, %u address refs, %u mismatches%s\n",
            ndl, nref, bad, bad ? " - LOGO RANGES WRONG, see above" : "");
}

/* ---- JPN font pixel banks (language.c) --------------------------------- */
/**
 * language.c:334/345 romCopy's 0x60/0x80-byte glyph cells from
 * base + (codepoint >> 1) * cellsize. Real ROM sizes (jfont 0xB700
 * map:6182, efont 0x1A80 map:6243) keep every in-range codepoint's read
 * in bounds. US build (LANG_US) never renders JPN text, so this is
 * defense in depth; zeroed glyphs would draw blank if it ever ran.
 */
u8 _jfontchardataSegmentRomStart[0xB700];
u8 _efontchardataSegmentRomStart[0x1A80];

/* ---- texture blob (image.c texLoad) ------------------------------------ */
/**
 * texLoad romCopy's from base + offset where offsets come from the
 * (asset-lane) g_Textures table and span the full N64 .images segment:
 * 0x2EEF20 bytes (map:7599/7607, ROM 0x8f8110..0xbe7030).
 *
 * TEXTURE WAVE: the segment is embedded byte-exact from
 * assets/images/combined/combined.bin (same 0x2EEF20 bytes, extracted in
 * ROM order - see assets/images/readme.md). No endian work: both GE's
 * 1172/zlib decompressors and fast3d's import_* helpers read BYTES.
 * The assembler include path for .incbin is set on this file in
 * CMakeLists (-Wa,-I.../assets/images/combined).
 */
#ifdef GE_ROMDATA_FALLBACK
__asm__(
    "    .section .data\n"
    "    .balign 16\n"
    "    .globl " ASM_SYM("port_imagesBlob") "\n"
    ASM_SYM("port_imagesBlob") ":\n"
    "    .incbin \"combined.bin\"\n"
    "    .balign 16\n"
    "    .text\n"
);
extern u8 port_imagesBlob[];
u8 *port_imagesSegmentRomStart = port_imagesBlob;
#else
u8 *port_imagesSegmentRomStart; /* romdata fills it, or the build refuses to run without a ROM */
#endif

/* ---- audio bank segments (music.c musicSeqPlayerInit) ------------------ */
/**
 * One asm block => exact adjacency for both size subtractions:
 *   sfx  bank image size  = _sfxtbl - _sfxctl  = 0x40
 *   inst bank image size  = _instrumentstbl - _instrumentsctl = 0x40
 * Each ctl image is a native-endian ALBankFile {revision=0, bankCount=1,
 * bankArray[0]=&portPcmBank} — a HOST pointer to the fake silent bank in
 * port/src/audio_stubs.c, which is why alBnkfNew can be a no-op: there
 * are no offsets left to patch. music.c copies the image and reads
 * bankArray[0] out of the copy (music.c:670/680); the pointer survives
 * memcpy. Real N64 sizes (0x5BC0/0x43A0) are NOT used: the game only
 * reaches bank contents through bankArray[0], and small images leave the
 * 0x2E000 music heap with more headroom than N64 had.
 *
 * _musicsampletbl is a native-endian RareALSeqBankFile (music.h:36):
 *   seqCount=64 (> the 63 track ids), 64 entries {addr=0x210, ulen=16,
 *   clen=16}, then at +0x210 a REAL mini stream: 11 72 (Rare 1172 magic,
 *   decompress.c:44) + 03 00 (deflate: final fixed-Huffman block, EOB) —
 *   inflates to 0 bytes and terminates.
 * Why crafted and not zeroed: musicSeqFileNew only rebases entries
 * i < seqCount; a zeroed table (seqCount=0) leaves address=0 for every
 * track, and musicTrackXPlay's `address < 0x10000` guard then recurses
 * into musicTrackXPlay(M_SHORT_SOLO_DEATH) forever -> stack overflow.
 * With seqCount=64 every address rebases to this blob (host address,
 * always >= 0x10000): the play path romCopy's 16 bytes, "decompresses"
 * the empty stream, and hands the empty seq to the no-op CSP stubs —
 * every music trigger is a safe silent no-op. GE's inflate MUST get this
 * valid stream: it cannot digest zeros (see _imagesSegmentRomStart note).
 * Layout: 4 + 64*8 = 516 used, pad to 0x210, 4 stream bytes, pad 12
 * (=> 0x220 total; the two romCopy's read ALIGN16(516)=528 and 16 bytes).
 */
/**
 * AUDIO PHASE 1: the ctl/tbl images are the REAL banks from assets/music
 * (byte-exact BIG-ENDIAN SGI .ctl format, revision 'B1'; sfx.ctl 0x5BC0,
 * instruments.ctl 0x43A0 - the exact N64 sizes). music.c still measures
 * each ctl image by symbol adjacency (_sfxtbl - _sfxctl), so the four
 * symbols stay in ROM order inside one asm block. alBnkfNew (now a real
 * BE-aware patcher in audio_stubs.c) converts the copied image's fields
 * to native and its offsets to pointers; the crafted portPcmBank fake is
 * no longer referenced from here.
 */
#ifdef GE_ROMDATA_FALLBACK
__asm__(
    "    .section .data\n"
    "    .balign 16\n"
    "    .globl " ASM_SYM("port_sfxctlBlob") "\n"
    ASM_SYM("port_sfxctlBlob") ":\n"
    "    .incbin \"sfx.ctl\"\n"
    "    .balign 16\n"
    "    .globl " ASM_SYM("port_sfxtblBlob") "\n"
    ASM_SYM("port_sfxtblBlob") ":\n"
    "    .incbin \"sfx.tbl\"\n"
    "    .balign 16\n"
    "    .globl " ASM_SYM("port_instrumentsctlBlob") "\n"
    ASM_SYM("port_instrumentsctlBlob") ":\n"
    "    .incbin \"instruments.ctl\"\n"
    "    .balign 16\n"
    "    .globl " ASM_SYM("port_instrumentstblBlob") "\n"
    ASM_SYM("port_instrumentstblBlob") ":\n"
    "    .incbin \"instruments.tbl\"\n"
    "    .balign 16\n"
    /* MUSIC PHASE: the REAL sequence bank (assets/music/music.sbk =
     * byte-exact BE segment image: u16 seqCount=63, u16 pad, 63 entries
     * {u32 offset, u16 ulen, u16 clen}, then the 1172-compressed midi
     * streams packed from 0x1FC - entry offsets chain exactly).
     * musicSeqPlayerInit's PC arm byteswaps the header it copies out;
     * the streams themselves are byte data for the 1172 inflater. */
    "    .globl " ASM_SYM("port_musicsampletblBlob") "\n"
    ASM_SYM("port_musicsampletblBlob") ":\n"
    "    .incbin \"music.sbk\"\n"
    "    .balign 16\n"
    "    .text\n"
);
extern u8 port_sfxctlBlob[], port_sfxtblBlob[], port_instrumentsctlBlob[], port_instrumentstblBlob[], port_musicsampletblBlob[];
u8 *port_sfxctlSegmentRomStart = port_sfxctlBlob;
u8 *port_sfxtblSegmentRomStart = port_sfxtblBlob;
u8 *port_instrumentsctlSegmentRomStart = port_instrumentsctlBlob;
u8 *port_instrumentstblSegmentRomStart = port_instrumentstblBlob;
u8 *port_musicsampletblSegmentRomStart = port_musicsampletblBlob;
#else
u8 *port_sfxctlSegmentRomStart;
u8 *port_sfxtblSegmentRomStart;
u8 *port_instrumentsctlSegmentRomStart;
u8 *port_instrumentstblSegmentRomStart;
u8 *port_musicsampletblSegmentRomStart;
#endif

/* ---- ROM loading: repoint the segment data at the ROM image ------ */
/**
 * Called by romdata.c once the ROM is parsed. Repoints every segment pointer
 * above, the gunbarrel pair (ramrom_data.c) and the 14 attract-demo table slots
 * (ramromreplay.c portRamromRebase) at the ROM buffer. This is safe because
 * readers only romCopy (memcpy) out of segments and never write them, which is
 * how the N64 worked too.
 *
 * music.c sizes the sound banks by pointer subtraction (tbl - ctl), so the ROM
 * must keep the same adjacency the asm blocks had (romseg_list.h).
 *
 * In GE_ROMDATA_FALLBACK builds each ROM span is first memcmp'd against the
 * compiled-in copy: "identical" on a stock ROM confirms the spans are exact,
 * while "DIFFERS" is expected on a mod and shows where it changed.
 */
extern u8 *port_unknown2, *port_unknown2_end;      /* ramrom_data.c: gunbarrel RLE image */
extern void *portRamromFdata(s32 index);          /* ramromreplay.c: the demo table */
extern void portRamromRebase(s32 index, void *fdata);

static void portRomdataSegProbe(const char *name, const u8 *old, const u8 *rom, u32 size)
{
#ifdef GE_ROMDATA_FALLBACK
    if (old != NULL && rom != NULL) {
        u32 i;
        for (i = 0; i < size && old[i] == rom[i]; i++) {
        }
        if (i == size) {
            portConLogf("ge: romdata: seg %-18s ROM bytes identical to the compiled-in copy (%u)\n", name, size);
        } else {
            portConLogf("ge: romdata: seg %-18s ROM DIFFERS from the compiled-in copy at byte %u of %u (a mod - expected - or a relocated segment)\n",
                    name, i, size);
        }
        return;
    }
#endif
    (void) old;
    (void) rom;
    portConLogf("ge: romdata: seg %-18s -> ROM (%u bytes)\n", name, size);
}

void portRomdataSegsApply(void)
{
    static const struct {
        const char *name;
        u8 **var;
    } segs[] = {
        { "images",         &port_imagesSegmentRomStart },
        { "sfxctl",         &port_sfxctlSegmentRomStart },
        { "sfxtbl",         &port_sfxtblSegmentRomStart },
        { "instrumentsctl", &port_instrumentsctlSegmentRomStart },
        { "instrumentstbl", &port_instrumentstblSegmentRomStart },
        { "musicsampletbl", &port_musicsampletblSegmentRomStart },
        { "gunbarrel",      &port_unknown2 },
    };
    static const char *const ramrom[] = {
        "ramrom_Dam_1", "ramrom_Dam_2", "ramrom_Facility_1", "ramrom_Facility_2", "ramrom_Facility_3",
        "ramrom_Runway_1", "ramrom_Runway_2", "ramrom_BunkerI_1", "ramrom_BunkerI_2", "ramrom_Silo_1",
        "ramrom_Silo_2", "ramrom_Frigate_1", "ramrom_Frigate_2", "ramrom_Train",
    };
    size_t i;
    int missing = 0;

    for (i = 0; i < sizeof(segs) / sizeof(segs[0]); i++) {
        u32 size = 0;
        const u8 *p = romdataSeg(segs[i].name, &size);
        if (p == NULL) {
            portConLogf("ge: romdata: seg %-18s NOT in this ROM - keeping the compiled-in copy%s\n", segs[i].name,
                    *segs[i].var == NULL ? " (NONE IN THIS BUILD - will crash)" : "");
            missing++;
            continue;
        }
        portRomdataSegProbe(segs[i].name, *segs[i].var, p, size);
        *segs[i].var = (u8 *) p;
        if (segs[i].var == &port_unknown2) {
            port_unknown2_end = (u8 *) p + size; /* title.c sizes the copy by end - start */
        }
    }
    for (i = 0; i < sizeof(ramrom) / sizeof(ramrom[0]); i++) {
        u32 size = 0;
        const u8 *p = romdataSeg(ramrom[i], &size);
        if (p == NULL) {
            portConLogf("ge: romdata: seg %-18s NOT in this ROM - keeping the compiled-in copy\n", ramrom[i]);
            missing++;
            continue;
        }
        portRomdataSegProbe(ramrom[i], (const u8 *) portRamromFdata((s32) i), p, size);
        portRamromRebase((s32) i, (void *) p);
    }
    portConLogf("ge: romdata: Phase B consumers on the ROM: images, music (5 segments), ramrom (14), gunbarrel%s\n",
            missing ? " - SOME MISSING, see above" : "");
}
