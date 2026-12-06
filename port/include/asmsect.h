/**
 * Section/size directives for the port's top-level __asm__() data blocks
 * (segments.c, ramrom_data.c), so one block assembles on every object format.
 *
 * ELF / PE-COFF (GNU as, the desktop builds): plain .bss/.data, .balign, and a
 * trailing .text. WebAssembly (the Emscripten browser build): every data
 * section needs a unique name plus the wasm flags string, alignment is a
 * power-of-two .p2align, each data symbol needs a .size (the wasm object
 * format records symbols as segment + offset + size), and there is no .text
 * to switch back to.
 *
 * Usage (string-literal concatenation, like ASM_SYM in asmsym.h):
 *   __asm__(
 *       ASM_SECT_BSS("port_fonts")
 *       ASM_ALIGN16
 *       "    .globl " ASM_SYM("foo") "\n"
 *       ASM_SYM("foo") ":\n"
 *       "    .space 0x100\n"
 *       ASM_SIZE("foo", "0x100")
 *       ASM_SECT_END
 *   );
 * Every label that C code reads must be followed by its ASM_SIZE.
 */
#ifndef PORT_ASMSECT_H
#define PORT_ASMSECT_H

#include "asmsym.h"

#ifdef __wasm__
#define ASM_SECT_BSS(tag)  "    .section .bss." tag ",\"\",@\n"
#define ASM_SECT_DATA(tag) "    .section .data." tag ",\"\",@\n"
#define ASM_ALIGN16        "    .p2align 4\n"
#define ASM_SIZE(sym, n)   "    .size " ASM_SYM(sym) ", " n "\n"
#define ASM_SECT_END       ""
#else
#define ASM_SECT_BSS(tag)  "    .section .bss\n"
#define ASM_SECT_DATA(tag) "    .section .data\n"
#define ASM_ALIGN16        "    .balign 16\n"
#define ASM_SIZE(sym, n)   ""
#define ASM_SECT_END       "    .text\n"
#endif

#endif /* PORT_ASMSECT_H */
