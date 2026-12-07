/**
 * gs_end.c - last object of the game's own sources on the link line
 * (CMakeLists.txt): marks where the game's .data and .bss end. See gamestate.h.
 */
__attribute__((used, aligned(16))) volatile int gsDataEnd = 0x47534532;   /* non-zero: .data */
__attribute__((used, aligned(16))) volatile int gsBssEnd;                 /* zero: .bss */
