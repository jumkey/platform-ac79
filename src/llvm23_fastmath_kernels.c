/*
 * Compiled with -ffast-math -fno-math-errno (LLVM 23 PI32V2) to verify
 * automatic copex lowering on real AC791N silicon.
 */
#include <math.h>
#include <stdint.h>

#if defined(__clang__) && __clang_major__ >= 23

__attribute__((noinline)) float fm_sqrtf(float x)   { return sqrtf(x); }
__attribute__((noinline)) float fm_sinf(float x)    { return sinf(x); }
__attribute__((noinline)) float fm_cosf(float x)    { return cosf(x); }
__attribute__((noinline)) float fm_tanf(float x)    { return tanf(x); }
__attribute__((noinline)) float fm_expf(float x)    { return expf(x); }
__attribute__((noinline)) float fm_exp2f(float x)   { return exp2f(x); }
__attribute__((noinline)) float fm_exp10f(float x)  { return __builtin_exp10f(x); }
__attribute__((noinline)) float fm_logf(float x)    { return logf(x); }
__attribute__((noinline)) float fm_log2f(float x)   { return log2f(x); }
__attribute__((noinline)) float fm_log10f(float x)  { return log10f(x); }
__attribute__((noinline)) float fm_pow2f(float y)   { return powf(2.0f, y); }
__attribute__((noinline)) float fm_pow10f(float y)  { return powf(10.0f, y); }
__attribute__((noinline)) float fm_pow35f(float y)  { return powf(3.5f, y); }
__attribute__((noinline)) float fm_pow_var(float x, float y) { return powf(x, y); }

__attribute__((noinline)) void fm_sincosf(float x, float *s_out, float *c_out)
{
    *s_out = sinf(x);
    *c_out = cosf(x);
}

#endif
