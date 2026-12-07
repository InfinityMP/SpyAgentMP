/**
 * gs_begin.c - first object of the game's own sources on the link line
 * (CMakeLists.txt): these two variables mark where the game's .data and .bss
 * start. gs_end.c marks where they end. See gamestate.h.
 */
__attribute__((used, aligned(16))) volatile int gsDataBegin = 0x47534231;   /* non-zero: .data */
__attribute__((used, aligned(16))) volatile int gsBssBegin;                 /* zero: .bss */
