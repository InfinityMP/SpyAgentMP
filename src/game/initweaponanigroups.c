/* wasm-sigfix: true signatures for calls made without a prototype
 * (scripts/port/wasm_sigfix_plan.py; wasm-ld traps on mismatches) */
#ifdef __wasm__
void initWeaponAnimGroups(void);
#endif /* wasm-sigfix */
#include <ultra64.h>
#include "model.h"

//uncomment when actor is worked on
//#include "chr.h"
#ifdef TARGET_N64
extern s32 get_ptr_allocated_block_for_vertices;
#else
/* PC: it is a function (chr.c); wasm-ld rejects a data/function mismatch */
void *get_ptr_allocated_block_for_vertices(int param_1);
#endif

void init_weapon_animation_groups_maybe(void) {
    set_vtxallocator(&get_ptr_allocated_block_for_vertices);
    initWeaponAnimGroups();
}
