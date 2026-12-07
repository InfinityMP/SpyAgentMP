/**
 * port_detmath.c - sinf, cosf, tanf, atanf and powf that give the same bits on
 * every PC.
 *
 * An online match only stays in step if every machine computes the same
 * floats. The C runtime's versions of these (32-bit mingw: the x87 fsin /
 * fpatan / fyl2x family) may round their last bit differently on different
 * CPUs - Intel and AMD do not promise the same transcendental results. The
 * game calls these every tick (view, lean, aim, the clock), so they are
 * defined here, overriding the runtime's: plain IEEE double arithmetic (SSE2,
 * -mfpmath=sse, no fused multiply-add), fixed polynomials, one rounding to
 * float at the end. sqrt is exact everywhere and comes from the runtime.
 *
 * Accuracy is well inside a float ulp of the true value for the ranges the
 * game uses; DETM_TEST builds a host-side comparison against libm.
 */
#pragma GCC optimize("fp-contract=off")

#include <math.h>   /* (the game's own math.h may be first on the path: builtins below) */
#include <stdint.h>
#include <string.h>

#define DETM_PIO2_HI 1.5707963267341256      /* pi/2 split: hi has 33 bits */
#define DETM_PIO2_LO 6.077100506506192e-11
#define DETM_2OPI 0.6366197723675814           /* 2/pi */
#define DETM_LN2_HI 0.6931471803691238         /* ln 2 split */
#define DETM_LN2_LO 1.9082149292705877e-10
#define DETM_PI 3.141592653589793
#define DETM_INF __builtin_huge_val()
#define DETM_INFF __builtin_huge_valf()
#define sqrt(x) __builtin_sqrt(x)
#define frexp(x, e) __builtin_frexp((x), (e))
#define ldexp(x, e) __builtin_ldexp((x), (e))

static int detmIsNan(double x)
{
    return x != x;
}

/* nearest integer, halves away from zero: plain arithmetic, no rounding mode */
static double detmRound(double x)
{
    return (x >= 0.0) ? (double) (int64_t) (x + 0.5) : -(double) (int64_t) (0.5 - x);
}

/* sin and cos of r, |r| <= pi/4 (Taylor, 7 terms: error ~1e-15) */
static double detmSinPoly(double r)
{
    const double z = r * r;
    return r + r * z * (-1.0 / 6 + z * (1.0 / 120 + z * (-1.0 / 5040 + z * (1.0 / 362880
            + z * (-1.0 / 39916800 + z * (1.0 / 6227020800.0 + z * (-1.0 / 1307674368000.0)))))));
}

static double detmCosPoly(double r)
{
    const double z = r * r;
    return 1.0 + z * (-0.5 + z * (1.0 / 24 + z * (-1.0 / 720 + z * (1.0 / 40320 + z * (-1.0 / 3628800
            + z * (1.0 / 479001600 + z * (-1.0 / 87178291200.0 + z * (1.0 / 20922789888000.0))))))));
}

/* x = k * pi/2 + r: r, and k mod 4 */
static double detmReduce(double x, int *quadrant)
{
    const double k = detmRound(x * DETM_2OPI);
    const int64_t ki = (int64_t) k;
    *quadrant = (int) (ki & 3);
    return (x - k * DETM_PIO2_HI) - k * DETM_PIO2_LO;
}

static double detmSin(double x)
{
    int q;
    const double r = detmReduce(x, &q);
    switch (q)
    {
        case 0: return detmSinPoly(r);
        case 1: return detmCosPoly(r);
        case 2: return -detmSinPoly(r);
        default: return -detmCosPoly(r);
    }
}

static double detmCos(double x)
{
    int q;
    const double r = detmReduce(x, &q);
    switch (q)
    {
        case 0: return detmCosPoly(r);
        case 1: return -detmSinPoly(r);
        case 2: return -detmCosPoly(r);
        default: return detmSinPoly(r);
    }
}

/* atan: halve the argument twice (atan x = 2 atan(x / (1 + sqrt(1 + x^2))))
 * after folding |x| > 1 onto 1/x, then the series */
static double detmAtan(double x)
{
    const int neg = x < 0.0;
    int inv = 0;
    double a = neg ? -x : x;
    double z, s, term;
    int i;

    if (a > 1.0)
    {
        a = 1.0 / a;
        inv = 1;
    }
    a = a / (1.0 + sqrt(1.0 + a * a));   /* <= tan(pi/8) */
    a = a / (1.0 + sqrt(1.0 + a * a));   /* <= tan(pi/16) ~ 0.199 */
    z = a * a;
    s = 0.0;
    term = a;
    for (i = 0; i < 12; i++)   /* a - a^3/3 + a^5/5 ...: 0.2^25/25 ~ 1e-19 */
    {
        s += ((i & 1) ? -term : term) / (double) (2 * i + 1);
        term *= z;
    }
    s *= 4.0;
    if (inv)
    {
        s = DETM_PI / 2 - s;
    }
    return neg ? -s : s;
}

/* log of a positive finite x */
static double detmLog(double x)
{
    int e;
    double m = frexp(x, &e);   /* exact: x = m * 2^e, m in [0.5, 1) */
    double s, z, sum, term;
    int i;

    if (m < 0.7071067811865476)
    {
        m *= 2.0;
        e--;
    }
    s = (m - 1.0) / (m + 1.0);   /* |s| <= 0.1716 */
    z = s * s;
    sum = 0.0;
    term = s;
    for (i = 0; i < 11; i++)   /* 2 (s + s^3/3 + ...): 0.1716^23 ~ 2e-18 */
    {
        sum += term / (double) (2 * i + 1);
        term *= z;
    }
    return 2.0 * sum + (double) e * DETM_LN2_LO + (double) e * DETM_LN2_HI;
}

static double detmExp(double y)
{
    double k, r, sum, term;
    int i;

    if (y > 709.0)
    {
        return DETM_INF;
    }
    if (y < -745.0)
    {
        return 0.0;
    }
    k = detmRound(y / (DETM_LN2_HI + DETM_LN2_LO));
    r = (y - k * DETM_LN2_HI) - k * DETM_LN2_LO;   /* |r| <= 0.35 */
    sum = 1.0;
    term = 1.0;
    for (i = 1; i <= 14; i++)   /* 0.35^15 / 15! ~ 1e-19 */
    {
        term *= r / (double) i;
        sum += term;
    }
    return ldexp(sum, (int) k);   /* exact scaling */
}

static double detmPow(double a, double b)
{
    if (b == 0.0)
    {
        return 1.0;
    }
    if (detmIsNan(a) || detmIsNan(b))
    {
        return a + b;
    }
    if (a == 0.0)
    {
        return (b > 0.0) ? 0.0 : DETM_INF;
    }
    if (a == 1.0)
    {
        return 1.0;
    }
    if (a < 0.0)
    {
        const double bi = detmRound(b);
        double v;
        if (bi != b)
        {
            return (a - a) / (a - a);   /* NaN */
        }
        v = detmExp(b * detmLog(-a));
        return (((int64_t) bi) & 1) ? -v : v;
    }
    if (a == DETM_INF)
    {
        return (b > 0.0) ? DETM_INF : 0.0;
    }
    return detmExp(b * detmLog(a));
}

/* large or non-finite arguments: still the same on every machine, just less exact */
static int detmBad(float x)
{
    return detmIsNan((double) x) || x == DETM_INFF || x == -DETM_INFF;
}

#ifdef DETM_TEST
#define DETM_NAME(n) detm_##n
#else
#define DETM_NAME(n) n
#endif

float DETM_NAME(sinf)(float x)
{
    return detmBad(x) ? (x - x) : (float) detmSin((double) x);
}

float DETM_NAME(cosf)(float x)
{
    return detmBad(x) ? (x - x) : (float) detmCos((double) x);
}

float DETM_NAME(tanf)(float x)
{
    if (detmBad(x))
    {
        return x - x;
    }
    return (float) (detmSin((double) x) / detmCos((double) x));
}

float DETM_NAME(atanf)(float x)
{
    if (detmIsNan((double) x))
    {
        return x;
    }
    return (float) detmAtan((double) x);
}

float DETM_NAME(powf)(float a, float b)
{
    return (float) detmPow((double) a, (double) b);
}

#ifdef DETM_TEST
#include <stdio.h>
#include <stdlib.h>

static int64_t ulps(float a, float b)
{
    int32_t ia, ib;
    if (a == b || (a != a && b != b))
    {
        return 0;
    }
    memcpy(&ia, &a, 4);
    memcpy(&ib, &b, 4);
    if (ia < 0) ia = (int32_t) 0x80000000 - ia;
    if (ib < 0) ib = (int32_t) 0x80000000 - ib;
    return llabs((int64_t) ia - ib);
}

int main(void)
{
    int64_t worst[5] = { 0 };
    long n, off[5] = { 0 };
    unsigned s = 12345;
    for (n = 0; n < 4000000; n++)
    {
        float x, y;
        s = s * 1103515245u + 12345u;
        x = ((float) (s >> 8) / 16777216.0f - 0.5f) * ((n & 3) == 0 ? 20000.0f : (n & 3) == 1 ? 64.0f : 8.0f);
        s = s * 1103515245u + 12345u;
        y = ((float) (s >> 8) / 16777216.0f) * 8.0f - 4.0f;
        {
            const float got[5] = { detm_sinf(x), detm_cosf(x), detm_tanf(x), detm_atanf(x), detm_powf(fabsf(x) * 0.01f, y) };
            const float want[5] = { sinf(x), cosf(x), tanf(x), atanf(x), powf(fabsf(x) * 0.01f, y) };
            int k;
            for (k = 0; k < 5; k++)
            {
                const int64_t u = ulps(got[k], want[k]);
                if (u > worst[k]) worst[k] = u;
                if (u > 0) off[k]++;
            }
        }
    }
    printf("worst ulps: sin %lld cos %lld tan %lld atan %lld pow %lld\n", (long long) worst[0], (long long) worst[1],
           (long long) worst[2], (long long) worst[3], (long long) worst[4]);
    printf("differ from glibc in 4M: sin %ld cos %ld tan %ld atan %ld pow %ld\n", off[0], off[1], off[2], off[3], off[4]);
    return 0;
}
#endif
