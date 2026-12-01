#ifndef FMATH_H
#define FMATH_H

#include <stdint.h>

#define FM_PI      3.14159265358979323846f
#define FM_HALF_PI 1.57079632679489661923f
#define FM_TWO_PI  6.28318530717958647692f

static inline float fm_fabsf(float x)
{
    union { float f; uint32_t u; } v = { .f = x };
    v.u &= 0x7FFFFFFFu;
    return v.f;
}

static inline float fm_copysignf(float mag, float sgn)
{
    union { float f; uint32_t u; } m = { .f = mag };
    union { float f; uint32_t u; } s = { .f = sgn };
    m.u = (m.u & 0x7FFFFFFFu) | (s.u & 0x80000000u);
    return m.f;
}

static inline float fm_fminf(float a, float b)
{
    return (a < b) ? a : b;
}

static inline float fm_fmaxf(float a, float b)
{
    return (a > b) ? a : b;
}

static inline float fm_clampf(float v, float lo, float hi)
{
    return fm_fminf(hi, fm_fmaxf(lo, v));
}

static inline float fm_sqrtf(float x)
{
    if (x <= 0.0f)
        return 0.0f;
#if defined(__SSE2__) || defined(__x86_64__)
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
#else
    union { float f; uint32_t u; } v = { .f = x };
    v.u = 0x1FBD1DF5u + (v.u >> 1);
    float y = v.f;
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return y;
#endif
}

#ifdef FLIGHT_FREESTANDING
#define FM_NOINLINE __attribute__((noinline))
#else
#define FM_NOINLINE
#endif

// Wrap angle into [-pi, pi] without calling fmodf/floorf.
static FM_NOINLINE float fm_wrap_pi(float x)
{
    float k = x * (1.0f / FM_TWO_PI);
    int32_t n = (int32_t)(k >= 0.0f ? (k + 0.5f) : (k - 0.5f));
    x -= (float)n * FM_TWO_PI;
    if (x > FM_PI) x -= FM_TWO_PI;
    if (x < -FM_PI) x += FM_TWO_PI;
    return x;
}

static FM_NOINLINE float fm_sinf(float x)
{
    x = fm_wrap_pi(x);
    if (x > FM_HALF_PI)
        x = FM_PI - x;
    else if (x < -FM_HALF_PI)
        x = -FM_PI - x;
    float x2 = x * x;
    // Degree-9 minimax polynomial on [-pi/2, pi/2], max error < 1e-6.
    return x * (1.0f + x2 * (-0.16666658f + x2 * (0.008333026f +
           x2 * (-0.00019807418f + x2 * 0.000002601903f))));
}

static inline float fm_cosf(float x)
{
    return fm_sinf(x + FM_HALF_PI);
}

static inline float fm_tanf(float x)
{
    float c = fm_cosf(x);
    if (fm_fabsf(c) < 1e-5f)
        c = fm_copysignf(1e-5f, c);
    return fm_sinf(x) / c;
}

static inline float fm_atan_unit(float z)
{
    // Rational/minimax approximation for |z| <= 1, max error < 5e-5 rad.
    float z2 = z * z;
    return z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f +
           z2 * (-0.0851330f + z2 * 0.0208351f))));
}

static FM_NOINLINE float fm_atan2f(float y, float x)
{
    float ax = fm_fabsf(x);
    float ay = fm_fabsf(y);
    if (ax < 1e-12f && ay < 1e-12f)
        return 0.0f;
    float a;
    if (ax >= ay) {
        a = fm_atan_unit(y / x);
        if (x < 0.0f)
            a += (y >= 0.0f) ? FM_PI : -FM_PI;
    } else {
        a = FM_HALF_PI - fm_atan_unit(x / y);
        if (y < 0.0f)
            a -= FM_PI;
    }
    return a;
}

static inline float fm_asinf(float x)
{
    x = fm_clampf(x, -1.0f, 1.0f);
    float c = fm_sqrtf(fm_fmaxf(0.0f, 1.0f - x * x));
    return fm_atan2f(x, c);
}

#endif
