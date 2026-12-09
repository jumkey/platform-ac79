#ifndef AC79_COPEX_H
#define AC79_COPEX_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * AC791N / PI32v2 hardware math coprocessor (copex) fast wrappers.
 *
 * Based on AC791N silicon characterization:
 * - Float modes (16..26) are DSP-grade fast math (non-IEEE-754: no -0.0,
 *   subnormal, Inf, or NaN handling; modes 22..26 clobber r_hi).
 *   - log/log2/log10 (mode 23): valid for normal positive floats in [2^-64, 2^64).
 *   - sin/cos/tan (mode 16): intended for moderate angles where rad/pi keeps
 *     fractional precision in binary32.
 * - Fixed-point modes (0..10) provide zero-float-overhead CORDIC math.
 * - Normal float +,-,*,/ already use the hardware FPU (-mcpu=r3 / fprev1).
 */

#define AC79_COPEX_INV_KC   0.607252935f  /* 1 / 1.646760258 */
#define AC79_COPEX_INV_KH   1.20749707f   /* 1 / 0.828159361 */
#define AC79_COPEX_INV_PI   0.318309886f  /* 1 / pi */
#define AC79_COPEX_PI       3.14159265f
#define AC79_COPEX_LN2      0.69314718f
#define AC79_COPEX_INV_LN2  1.44269504f
#define AC79_COPEX_LN10     2.30258509f
#define AC79_COPEX_INV_LN10 0.43429448f

static inline uint32_t ac79_f2u(float x)
{
    union {
        float f;
        uint32_t u;
    } v;
    v.f = x;
    return v.u;
}

static inline float ac79_u2f(uint32_t u)
{
    union {
        uint32_t u;
        float f;
    } v;
    v.u = u;
    return v.f;
}

#if !defined(__x86_64__) && !defined(__aarch64__) && !defined(__arm__)

#if defined(__has_builtin)
#if __has_builtin(__builtin_pi32v2_copex)
#define AC79_COPEX_USE_BUILTIN 1
#endif
#endif

#if defined(AC79_COPEX_USE_BUILTIN)
#define AC79_COPEX_EXEC(pair_u64, mode_imm) \
    do { (pair_u64) = __builtin_pi32v2_copex((pair_u64), (mode_imm)); } while (0)
#else
#define AC79_COPEX_EXEC(pair_u64, mode_imm) \
    __asm__ volatile ("%0 = copex(%0) (%1)" : "+r"(pair_u64) : "i"(mode_imm))
#endif

/* --- Single-precision float fast math (modes 16..24) --- */

static inline float ac79_fast_expf(float x)
{
    uint64_t p = (uint64_t)ac79_f2u(x);
    AC79_COPEX_EXEC(p, 22);
    return ac79_u2f((uint32_t)p);
}

static inline float ac79_fast_exp2f(float x)
{
    return ac79_fast_expf(x * AC79_COPEX_LN2);
}

static inline float ac79_fast_exp10f(float x)
{
    return ac79_fast_expf(x * AC79_COPEX_LN10);
}

static inline float ac79_fast_logf(float x)
{
    if (x <= 0.0f) {
        return -3.40282347e+38f;
    }
    uint64_t p = (uint64_t)ac79_f2u(x);
    AC79_COPEX_EXEC(p, 23);
    return ac79_u2f((uint32_t)p);
}

static inline float ac79_fast_log2f(float x)
{
    if (x <= 0.0f) {
        return -3.40282347e+38f;
    }
    return ac79_fast_logf(x) * AC79_COPEX_INV_LN2;
}

static inline float ac79_fast_log10f(float x)
{
    if (x <= 0.0f) {
        return -3.40282347e+38f;
    }
    return ac79_fast_logf(x) * AC79_COPEX_INV_LN10;
}

static inline float ac79_fast_sqrtf(float x)
{
    if (x <= 0.0f) {
        return 0.0f;
    }
    uint64_t p = (uint64_t)ac79_f2u(x);
    AC79_COPEX_EXEC(p, 24);
    return ac79_u2f((uint32_t)p) * AC79_COPEX_INV_KH;
}

static inline void ac79_fast_sincosf(float rad, float *out_sin, float *out_cos)
{
    uint64_t p = (uint64_t)ac79_f2u(rad * AC79_COPEX_INV_PI);
    AC79_COPEX_EXEC(p, 16);
    if (out_cos) {
        *out_cos = ac79_u2f((uint32_t)p);
    }
    if (out_sin) {
        *out_sin = ac79_u2f((uint32_t)(p >> 32));
    }
}

static inline float ac79_fast_sinf(float rad)
{
    uint64_t p = (uint64_t)ac79_f2u(rad * AC79_COPEX_INV_PI);
    AC79_COPEX_EXEC(p, 16);
    return ac79_u2f((uint32_t)(p >> 32));
}

static inline float ac79_fast_cosf(float rad)
{
    uint64_t p = (uint64_t)ac79_f2u(rad * AC79_COPEX_INV_PI);
    AC79_COPEX_EXEC(p, 16);
    return ac79_u2f((uint32_t)p);
}

static inline float ac79_fast_tanf(float rad)
{
    uint64_t p = (uint64_t)ac79_f2u(rad * AC79_COPEX_INV_PI);
    AC79_COPEX_EXEC(p, 16);
    float c = ac79_u2f((uint32_t)p);
    float s = ac79_u2f((uint32_t)(p >> 32));
    return s / c;
}

static inline float ac79_fast_atan2f(float y, float x)
{
    uint64_t p = ((uint64_t)ac79_f2u(y) << 32) | (uint64_t)ac79_f2u(x);
    AC79_COPEX_EXEC(p, 17);
    return ac79_u2f((uint32_t)(p >> 32)) * AC79_COPEX_PI;
}

static inline float ac79_fast_hypotf(float x, float y)
{
    uint64_t p = ((uint64_t)ac79_f2u(y) << 32) | (uint64_t)ac79_f2u(x);
    AC79_COPEX_EXEC(p, 17);
    return ac79_u2f((uint32_t)p) * AC79_COPEX_INV_KC;
}

static inline void ac79_fast_cosh_sinhf(float x, float *out_cosh, float *out_sinh)
{
    uint64_t p = (uint64_t)ac79_f2u(x);
    AC79_COPEX_EXEC(p, 19);
    if (out_cosh) {
        *out_cosh = ac79_u2f((uint32_t)p);
    }
    if (out_sinh) {
        *out_sinh = ac79_u2f((uint32_t)(p >> 32));
    }
}

static inline float ac79_fast_atanhf(float x)
{
    uint64_t p = ((uint64_t)ac79_f2u(x) << 32) | (uint64_t)0x3F800000U;
    AC79_COPEX_EXEC(p, 20);
    return ac79_u2f((uint32_t)(p >> 32));
}

/* --- Fixed-point CORDIC fast math (modes 0..8) --- */

/* Input x_q24_pi is signed Q24 in units of pi radians; outputs are signed Q29. */
static inline void ac79_fix_sincos_q29(int32_t x_q24_pi, int32_t *out_sin_q29, int32_t *out_cos_q29)
{
    uint64_t p = (uint64_t)(uint32_t)x_q24_pi;
    AC79_COPEX_EXEC(p, 0);
    if (out_cos_q29) {
        *out_cos_q29 = (int32_t)(uint32_t)p;
    }
    if (out_sin_q29) {
        *out_sin_q29 = (int32_t)(uint32_t)(p >> 32);
    }
}

/* Returns atan2(y, x) / pi in signed Q29 (|x|, |y| <= 0x7fffffff). */
static inline int32_t ac79_fix_atan2_q29(int32_t y, int32_t x)
{
    uint64_t p = ((uint64_t)(uint32_t)y << 32) | (uint64_t)(uint32_t)x;
    AC79_COPEX_EXEC(p, 1);
    return (int32_t)(uint32_t)p;
}

/* Returns hypot(x, y) * K_c as mantissa * 2^(-*out_q). */
static inline int32_t ac79_fix_hypot_raw(int32_t x, int32_t y, int8_t *out_q)
{
    uint64_t p = ((uint64_t)(uint32_t)y << 32) | (uint64_t)(uint32_t)x;
    AC79_COPEX_EXEC(p, 2);
    if (out_q) {
        *out_q = (int8_t)(uint8_t)(p >> 32);
    }
    return (int32_t)(uint32_t)p;
}

/* Returns ln(x * 2^(-q_in)) in signed Q24 (x > 0). */
static inline int32_t ac79_fix_ln_q24(int32_t x, int8_t q_in)
{
    if (x <= 0) {
        return (int32_t)0x80000000U;
    }
    uint64_t p = ((uint64_t)(uint32_t)(int32_t)q_in << 32) | (uint64_t)(uint32_t)x;
    AC79_COPEX_EXEC(p, 7);
    return (int32_t)(uint32_t)p;
}

/* Returns sqrt(x * 2^(-q_in)) * K_h as mantissa * 2^(-*out_q) (x >= 0). */
static inline int32_t ac79_fix_sqrt_raw(int32_t x, int8_t q_in, int32_t *out_q)
{
    if (x <= 0) {
        if (out_q) {
            *out_q = 0;
        }
        return 0;
    }
    uint64_t p = ((uint64_t)(uint32_t)(int32_t)q_in << 32) | (uint64_t)(uint32_t)x;
    AC79_COPEX_EXEC(p, 8);
    if (out_q) {
        *out_q = (int32_t)(uint32_t)(p >> 32);
    }
    return (int32_t)(uint32_t)p;
}

#else

#include <math.h>

static inline float ac79_fast_expf(float x) { return expf(x); }
static inline float ac79_fast_exp2f(float x) { return exp2f(x); }
static inline float ac79_fast_exp10f(float x) { return powf(10.0f, x); }
static inline float ac79_fast_logf(float x) { return (x <= 0.0f) ? -3.40282347e+38f : logf(x); }
static inline float ac79_fast_log2f(float x) { return (x <= 0.0f) ? -3.40282347e+38f : log2f(x); }
static inline float ac79_fast_log10f(float x) { return (x <= 0.0f) ? -3.40282347e+38f : log10f(x); }
static inline float ac79_fast_sqrtf(float x) { return (x <= 0.0f) ? 0.0f : sqrtf(x); }
static inline void ac79_fast_sincosf(float rad, float *out_sin, float *out_cos)
{
    if (out_sin) *out_sin = sinf(rad);
    if (out_cos) *out_cos = cosf(rad);
}
static inline float ac79_fast_sinf(float rad) { return sinf(rad); }
static inline float ac79_fast_cosf(float rad) { return cosf(rad); }
static inline float ac79_fast_tanf(float rad) { return tanf(rad); }
static inline float ac79_fast_atan2f(float y, float x) { return atan2f(y, x); }
static inline float ac79_fast_hypotf(float x, float y) { return hypotf(x, y); }
static inline void ac79_fast_cosh_sinhf(float x, float *out_cosh, float *out_sinh)
{
    if (out_cosh) *out_cosh = coshf(x);
    if (out_sinh) *out_sinh = sinhf(x);
}
static inline float ac79_fast_atanhf(float x) { return atanhf(x); }

#endif

#ifdef __cplusplus
}
#endif

#endif /* AC79_COPEX_H */
