#include <Arduino.h>
#include "ac79_copex.h"
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__clang__) && __clang_major__ >= 23

static inline uint32_t f2u(float f)
{
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

static inline float u2f(uint32_t u)
{
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

static uint32_t ulp_diff(float a, float b)
{
    uint32_t ua = f2u(a);
    uint32_t ub = f2u(b);
    if (std::isnan(a) && std::isnan(b)) {
        return 0U;
    }
    if (std::isnan(a) || std::isnan(b)) {
        return 0xFFFFFFFFU;
    }
    /* Map IEEE-754 float bits to monotonic signed-magnitude ordered uint32 */
    int32_t ia = (ua & 0x80000000U) ? (int32_t)(0x80000000U - ua) : (int32_t)ua;
    int32_t ib = (ub & 0x80000000U) ? (int32_t)(0x80000000U - ub) : (int32_t)ub;
    int64_t d = (int64_t)ia - (int64_t)ib;
    return (uint32_t)(d < 0 ? -d : d);
}

/* ---------- Suite 1: Strict IEEE-754 madd.f / msub.f ---------- */

static __attribute__((noinline)) float hw_maddf(float a, float b, float c)
{
    return a * b + c;
}

static __attribute__((noinline)) float hw_msubf(float a, float b, float c)
{
    return c - a * b;
}

static __attribute__((noinline)) float ref_maddf(float a, float b, float c)
{
    volatile float p = a * b;
    return p + c;
}

static __attribute__((noinline)) float ref_msubf(float a, float b, float c)
{
    volatile float p = a * b;
    return c - p;
}

static __attribute__((noinline)) float strict_sqrtf(float x)
{
    return sqrtf(x);
}

/* ---------- Suite 2: __builtin_pi32v2_copex vs raw .short ---------- */

#if defined(AC79_COPEX_USE_BUILTIN)
#define RAW_COPEX_CASE(M) \
static __attribute__((noinline)) uint64_t raw_copex_##M(uint32_t lo, uint32_t hi) { \
    register uint32_t r0 __asm__("r0") = lo; \
    register uint32_t r1 __asm__("r1") = hi; \
    __asm__ volatile (".short 0xe1ff, " #M "\n\t" : "+r"(r0), "+r"(r1) :: "memory"); \
    return ((uint64_t)r1 << 32) | (uint64_t)r0; \
} \
static __attribute__((noinline)) uint64_t blt_copex_##M(uint32_t lo, uint32_t hi) { \
    uint64_t pair = ((uint64_t)hi << 32) | (uint64_t)lo; \
    return __builtin_pi32v2_copex(pair, M); \
}
#else
#define RAW_COPEX_CASE(M) \
static __attribute__((noinline)) uint64_t raw_copex_##M(uint32_t lo, uint32_t hi) { \
    register uint32_t r0 __asm__("r0") = lo; \
    register uint32_t r1 __asm__("r1") = hi; \
    __asm__ volatile (".short 0xe1ff, " #M "\n\t" : "+r"(r0), "+r"(r1) :: "memory"); \
    return ((uint64_t)r1 << 32) | (uint64_t)r0; \
}
#endif

#if defined(AC79_COPEX_USE_BUILTIN)
RAW_COPEX_CASE(0)
RAW_COPEX_CASE(1)
RAW_COPEX_CASE(2)
RAW_COPEX_CASE(6)
RAW_COPEX_CASE(7)
RAW_COPEX_CASE(8)
RAW_COPEX_CASE(9)
RAW_COPEX_CASE(10)
RAW_COPEX_CASE(11)
RAW_COPEX_CASE(12)
RAW_COPEX_CASE(13)
RAW_COPEX_CASE(14)
RAW_COPEX_CASE(16)
RAW_COPEX_CASE(17)
RAW_COPEX_CASE(18)
RAW_COPEX_CASE(22)
RAW_COPEX_CASE(23)
RAW_COPEX_CASE(24)
RAW_COPEX_CASE(25)
RAW_COPEX_CASE(26)
#else
RAW_COPEX_CASE(9)
#endif

/* ---------- Suite 4: VLA + 64-bit GPR64 register pressure (R7_R6 fix) ---------- */

static __attribute__((noinline)) void vla_touch(int32_t *buf, int n)
{
    for (int i = 0; i < n; i++) {
        buf[i] = (int32_t)(i * 131 + 7);
    }
}

static __attribute__((noinline)) int64_t vla_mul64_stress(
    int n, int32_t a, int32_t b, int32_t c, int32_t d, int32_t e, int32_t f)
{
    int32_t buf[n]; /* Dynamic VLA -> forces r7 = sp frame pointer */
    vla_touch(buf, n);

    int64_t p0 = (int64_t)a * (int64_t)b;
    int64_t p1 = (int64_t)c * (int64_t)d;
    int64_t p2 = (int64_t)e * (int64_t)f;
    int64_t p3 = (int64_t)(a ^ c) * (int64_t)(b ^ d);
    uint64_t cp = ((uint64_t)(uint32_t)d << 32) | (uint32_t)a;
    AC79_COPEX_EXEC(cp, 9);

    int64_t acc = (p0 >> 5) + (p1 >> 7) + (p2 >> 9) + (p3 >> 3) + (int64_t)(int32_t)(cp & 0xFFFFFFFFU);
    for (int i = 0; i < n; i++) {
        acc += (int64_t)buf[i] * (int64_t)(a + i);
    }
    return acc;
}

void run_llvm23_hw_verify(void)
{
    Serial.println("[LLVM23-VERIFY] === Bit-level Hardware Verification on AC791N ===");
    uint32_t total_fail = 0U;

    /* ---- Suite 1: Strict IEEE-754 madd.f / msub.f ---- */
    {
        struct MacVec { uint32_t a, b, c; };
        static const MacVec kMacs[] = {
            { 0x3F800000U, 0x40000000U, 0x40400000U }, /* 1.0 * 2.0 + 3.0 */
            { 0xBF800000U, 0x40200000U, 0x3FC00000U }, /* -1.0 * 2.5 + 1.5 */
            { 0x3F800001U, 0x3F800001U, 0xBF800002U }, /* FMA vs non-FMA cancellation test! */
            { 0x3FAAAAAAU, 0x3FCCCCCCU, 0xBF800000U }, /* rounding tie test */
            { 0x00000000U, 0x00000000U, 0x80000000U }, /* +0 * +0 + (-0) */
            { 0x80000000U, 0x00000000U, 0x80000000U }, /* -0 * +0 + (-0) */
            { 0x80000000U, 0x80000000U, 0x00000000U }, /* -0 * -0 + (+0) */
            { 0x00000001U, 0x40000000U, 0x3F800000U }, /* subnormal * 2 + 1 */
            { 0x7F7FFFFFU, 0x3F000000U, 0x7F7FFFFFU }, /* near FLT_MAX */
            { 0x7F800000U, 0x3F800000U, 0xFF800000U }, /* Inf * 1 + (-Inf) -> NaN */
            { 0x7FC00000U, 0x3F800000U, 0x3F800000U }, /* qNaN * 1 + 1 -> NaN */
            { 0x42F6E979U, 0xC1200000U, 0x449A522BU }, /* 123.456 * -10.0 + 1234.5678 */
        };
        uint32_t fails = 0U;
        for (size_t i = 0U; i < sizeof(kMacs) / sizeof(kMacs[0]); i++) {
            float a = u2f(kMacs[i].a), b = u2f(kMacs[i].b), c = u2f(kMacs[i].c);
            uint32_t g_add = f2u(hw_maddf(a, b, c));
            uint32_t r_add = f2u(ref_maddf(a, b, c));
            bool ok_add = (g_add == r_add) || (std::isnan(u2f(g_add)) && std::isnan(u2f(r_add)));
            if (!ok_add) {
                Serial.printf("[LLVM23-VERIFY] FAIL madd[%u]: got=%08x ref=%08x\n",
                              (unsigned)i, (unsigned)g_add, (unsigned)r_add);
                fails++;
            }
            uint32_t g_sub = f2u(hw_msubf(a, b, c));
            uint32_t r_sub = f2u(ref_msubf(a, b, c));
            bool ok_sub = (g_sub == r_sub) || (std::isnan(u2f(g_sub)) && std::isnan(u2f(r_sub)));
            if (!ok_sub) {
                Serial.printf("[LLVM23-VERIFY] FAIL msub[%u]: got=%08x ref=%08x\n",
                              (unsigned)i, (unsigned)g_sub, (unsigned)r_sub);
                fails++;
            }
        }
        Serial.printf("[LLVM23-VERIFY] S1 madd.f/msub.f strict IEEE-754 (24 cases): %s (fails=%u)\n",
                      fails == 0U ? "PASS" : "FAIL", (unsigned)fails);
        total_fail += fails;
    }

    /* ---- Suite 2: __builtin_pi32v2_copex bit-exact vs raw .short ---- */
#if defined(AC79_COPEX_USE_BUILTIN)
    {
        typedef uint64_t (*copex_pair_fn)(uint32_t, uint32_t);
        struct BltCase { int mode; copex_pair_fn raw; copex_pair_fn blt; uint32_t lo; uint32_t hi; };
        static const BltCase kBlt[] = {
            {  0, raw_copex_0,  blt_copex_0,  0x00800000U, 0U },
            {  1, raw_copex_1,  blt_copex_1,  1000U, 500U },
            {  2, raw_copex_2,  blt_copex_2,  3000U, 4000U },
            {  6, raw_copex_6,  blt_copex_6,  0x01000000U, 0U },
            {  7, raw_copex_7,  blt_copex_7,  0x01800000U, 24U },
            {  8, raw_copex_8,  blt_copex_8,  0x04000000U, 24U },
            {  9, raw_copex_9,  blt_copex_9,  12345U, 6789U },
            { 10, raw_copex_10, blt_copex_10, 1000U, 3500U },
            { 11, raw_copex_11, blt_copex_11, 0x3FC00000U, 0x40200000U },
            { 12, raw_copex_12, blt_copex_12, 0x3FC00000U, 0x40200000U },
            { 13, raw_copex_13, blt_copex_13, 0x42F6E979U, 0U },
            { 14, raw_copex_14, blt_copex_14, 123456U, 0U },
            { 16, raw_copex_16, blt_copex_16, 0x3F000000U, 0U },
            { 17, raw_copex_17, blt_copex_17, 0x3F800000U, 0x3F000000U },
            { 18, raw_copex_18, blt_copex_18, 0x40400000U, 0x40800000U },
            { 22, raw_copex_22, blt_copex_22, 0x3F800000U, 0U },
            { 23, raw_copex_23, blt_copex_23, 0x402DF854U, 0U },
            { 24, raw_copex_24, blt_copex_24, 0x41100000U, 0U },
            { 25, raw_copex_25, blt_copex_25, 0x3FC00000U, 0x40200000U },
            { 26, raw_copex_26, blt_copex_26, 0x40400000U, 0x41100000U },
        };
        uint32_t fails = 0U;
        for (size_t i = 0U; i < sizeof(kBlt) / sizeof(kBlt[0]); i++) {
            uint64_t r = kBlt[i].raw(kBlt[i].lo, kBlt[i].hi);
            uint64_t b = kBlt[i].blt(kBlt[i].lo, kBlt[i].hi);
            if (r != b) {
                Serial.printf("[LLVM23-VERIFY] FAIL builtin m=%d: got=%08x/%08x raw=%08x/%08x\n",
                              kBlt[i].mode,
                              (unsigned)(b & 0xFFFFFFFFU), (unsigned)(b >> 32),
                              (unsigned)(r & 0xFFFFFFFFU), (unsigned)(r >> 32));
                fails++;
            }
        }
        Serial.printf("[LLVM23-VERIFY] S2 __builtin_pi32v2_copex (20 modes, bit-exact): %s (fails=%u)\n",
                      fails == 0U ? "PASS" : "FAIL", (unsigned)fails);
        total_fail += fails;
    }
#else
    Serial.println("[LLVM23-VERIFY] S2 __builtin_pi32v2_copex: SKIPPED (using inline asm fallback)");
#endif

    /* ---- Suite 3: ac79_copex.h wrappers via __builtin_pi32v2_copex ---- */
    {
        uint32_t fails = 0U;
        auto check_unary = [&](const char *name, float (*fn)(float), float (*ref_fn)(float),
                               const float *xs, size_t n, uint32_t max_allowed_ulp) {
            uint32_t max_u = 0U;
            float max_abs = 0.0f;
            uint32_t worst_x = 0U, worst_g = 0U, worst_r = 0U;
            for (size_t i = 0U; i < n; i++) {
                float g = fn(xs[i]);
                float r = ref_fn(xs[i]);
                float ad = fabsf(g - r);
                if (ad > max_abs) {
                    max_abs = ad;
                }
                /* Measure ULP when |ref| >= 1e-3; near 0 CORDIC has ~1e-7 abs residual. */
                uint32_t u = (fabsf(r) >= 1e-3f) ? ulp_diff(g, r) : 0U;
                if (u > max_u || (max_u == 0U && ad >= max_abs)) {
                    if (u > max_u) {
                        max_u = u;
                    }
                    worst_x = f2u(xs[i]);
                    worst_g = f2u(g);
                    worst_r = f2u(r);
                }
            }
            uint32_t abs_e7 = (uint32_t)(max_abs * 10000000.0f + 0.5f);
            bool ok = (max_u <= max_allowed_ulp);
            if (!ok) fails++;
            Serial.printf("[LLVM23-VERIFY]   %-8s max_ulp=%3u (lim=%3u) abs=%ue-7 x=%08x got=%08x ref=%08x %s\n",
                          name, (unsigned)max_u, (unsigned)max_allowed_ulp,
                          (unsigned)abs_e7, (unsigned)worst_x, (unsigned)worst_g, (unsigned)worst_r,
                          ok ? "OK" : "FAIL");
        };

        static const float kPos[]  = { 0.05f, 0.25f, 0.5f, 1.0f, 1.5f, 2.0f, 3.1415926f, 9.0f, 16.0f, 100.0f };
        static const float kTrig[] = { -3.0f, -1.5f, -0.75f, -0.1f, 0.0f, 0.1f, 0.5f, 1.0f, 1.5f, 2.5f, 3.0f };
        /* Omit 0.0f from newlib tanf() ref: JieLi libm.a __kernel_tanf speculatively executes -1.0f/0.0f and trips EMU div0_err! */
        static const float kTan[]  = { -1.2f, -0.75f, -0.25f, 0.25f, 0.5f, 1.0f, 1.2f };
        static const float kExp[]  = { -4.0f, -2.0f, -0.5f, 0.0f, 0.5f, 1.0f, 2.0f, 4.0f };

        auto ref_exp10f = [](float x) -> float { return powf(10.0f, x); };

        Serial.println("[LLVM23-VERIFY] S3 ac79_copex.h (__builtin_pi32v2_copex wrappers):");
        check_unary("sqrtf",  ac79_fast_sqrtf,  sqrtf,      kPos,  sizeof(kPos)/4,  4U);
        check_unary("sinf",   ac79_fast_sinf,   sinf,       kTrig, sizeof(kTrig)/4, 24U);
        check_unary("cosf",   ac79_fast_cosf,   cosf,       kTrig, sizeof(kTrig)/4, 24U);
        check_unary("tanf",   ac79_fast_tanf,   tanf,       kTan,  sizeof(kTan)/4,  32U);
        {
            /* Verify ac79_fast_tanf(0.0f) directly without calling libm tanf(0.0f) */
            float t0 = ac79_fast_tanf(0.0f);
            bool t0_ok = (fabsf(t0) < 1e-6f);
            if (!t0_ok) fails++;
            Serial.printf("[LLVM23-VERIFY]   tanf(0)  got=%08x %s\n", (unsigned)f2u(t0), t0_ok ? "OK" : "FAIL");
        }
        check_unary("expf",   ac79_fast_expf,   expf,       kExp,  sizeof(kExp)/4,  8U);
        check_unary("exp2f",  ac79_fast_exp2f,  exp2f,      kExp,  sizeof(kExp)/4,  12U);
        check_unary("exp10f", ac79_fast_exp10f, ref_exp10f, kExp,  sizeof(kExp)/4,  24U);
        check_unary("logf",   ac79_fast_logf,   logf,       kPos,  sizeof(kPos)/4,  8U);
        check_unary("log2f",  ac79_fast_log2f,  log2f,      kPos,  sizeof(kPos)/4,  12U);
        check_unary("log10f", ac79_fast_log10f, log10f,     kPos,  sizeof(kPos)/4,  12U);

        /* Fused sincos check */
        uint32_t sc_max = 0U;
        for (size_t i = 0U; i < sizeof(kTrig) / 4; i++) {
            float s = 0.0f, c = 0.0f;
            ac79_fast_sincosf(kTrig[i], &s, &c);
            float rs = sinf(kTrig[i]), rc = cosf(kTrig[i]);
            uint32_t us = (fabsf(rs) >= 1e-3f) ? ulp_diff(s, rs) : 0U;
            uint32_t uc = (fabsf(rc) >= 1e-3f) ? ulp_diff(c, rc) : 0U;
            if (us > sc_max) sc_max = us;
            if (uc > sc_max) sc_max = uc;
        }
        bool sc_ok = (sc_max <= 24U);
        if (!sc_ok) fails++;
        Serial.printf("[LLVM23-VERIFY]   %-8s max_ulp=%3u (lim= 24) %s\n",
                      "sincos", (unsigned)sc_max, sc_ok ? "OK" : "FAIL");

        /* atan2f & hypotf check (mode 17) */
        static const float kXY[][2] = { {1.0f, 1.0f}, {3.0f, 4.0f}, {-2.0f, 1.5f}, {0.5f, -2.5f}, {-1.0f, -1.0f} };
        uint32_t atan2_max = 0U, hypot_max = 0U;
        for (size_t i = 0U; i < sizeof(kXY) / sizeof(kXY[0]); i++) {
            float x = kXY[i][0], y = kXY[i][1];
            uint32_t ua = ulp_diff(ac79_fast_atan2f(y, x), atan2f(y, x));
            uint32_t uh = ulp_diff(ac79_fast_hypotf(x, y), hypotf(x, y));
            if (ua > atan2_max) atan2_max = ua;
            if (uh > hypot_max) hypot_max = uh;
        }
        bool ah_ok = (atan2_max <= 24U) && (hypot_max <= 16U);
        if (!ah_ok) fails++;
        Serial.printf("[LLVM23-VERIFY]   atan2f   max_ulp=%3u (lim= 24) hypotf max_ulp=%3u (lim= 16) %s\n",
                      (unsigned)atan2_max, (unsigned)hypot_max, ah_ok ? "OK" : "FAIL");

        /* Strict IEEE check: standard sqrtf(-0.0f) must remain -0.0f (0x80000000). */
        uint32_t s_neg0 = f2u(strict_sqrtf(u2f(0x80000000U)));
        bool gate_ok = (s_neg0 == 0x80000000U);
        if (!gate_ok) fails++;
        Serial.printf("[LLVM23-VERIFY]   strict_ieee sqrt(-0)=%08x (expect 80000000) %s\n",
                      (unsigned)s_neg0, gate_ok ? "OK" : "FAIL");

        total_fail += fails;
    }

    /* ---- Suite 4: VLA + 64-bit GPR64 register pressure (R7_R6 fix) ---- */
    {
        uint32_t fails = 0U;
        const int ns[4] = { 7, 19, 33, 64 };
        for (int k = 0; k < 4; k++) {
            int n = ns[k];
            int32_t a = 123456 + k * 17;
            int32_t b = -78901 - k * 31;
            int32_t c = 54321 + k * 13;
            int32_t d = 98765 - k * 29;
            int32_t e = -33333 + k * 11;
            int32_t f = 44444 + k * 23;
            int64_t got = vla_mul64_stress(n, a, b, c, d, e, f);

            /* Compute independent non-VLA reference */
            uint64_t cp = raw_copex_9((uint32_t)a, (uint32_t)d);
            int64_t ref = ((int64_t)a * b >> 5) + ((int64_t)c * d >> 7) +
                          ((int64_t)e * f >> 9) + ((int64_t)(a ^ c) * (b ^ d) >> 3) +
                          (int64_t)(int32_t)(cp & 0xFFFFFFFFU);
            for (int i = 0; i < n; i++) {
                ref += (int64_t)(i * 131 + 7) * (int64_t)(a + i);
            }
            if (got != ref) {
                Serial.printf("[LLVM23-VERIFY] FAIL VLA n=%d: got=%08x_%08x ref=%08x_%08x\n",
                              n, (unsigned)((uint64_t)got >> 32), (unsigned)(got & 0xFFFFFFFFU),
                              (unsigned)((uint64_t)ref >> 32), (unsigned)(ref & 0xFFFFFFFFU));
                fails++;
            }
        }
        Serial.printf("[LLVM23-VERIFY] S4 VLA + 64-bit R7_R6 reservation (4 sizes): %s (fails=%u)\n",
                      fails == 0U ? "PASS" : "FAIL", (unsigned)fails);
        total_fail += fails;
    }

    Serial.printf("[LLVM23-VERIFY] === SUMMARY: %s (total_fails=%u) ===\n",
                  total_fail == 0U ? "ALL PASS" : "FAIL", (unsigned)total_fail);
}

#else
void run_llvm23_hw_verify(void)
{
    Serial.println("[LLVM23-VERIFY] Skipped (not built with LLVM 23+)");
}
#endif
