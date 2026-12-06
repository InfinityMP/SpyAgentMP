#ifndef _MATH_ASINACOS_H_
#define _MATH_ASINACOS_H_

#include <ultra64.h>

#ifdef __wasm__
/* The browser build links everything (SDL, libc) into one module, where
 * these fixed-point N64 versions would replace libm's double asin/acos for
 * SDL too; give them their own names. */
#define acos port_n64_acos
#define asin port_n64_asin
#endif

u16 acos(s16 arg0);
s16 asin(s16 arg0);

#endif
