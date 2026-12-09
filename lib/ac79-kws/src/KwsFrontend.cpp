#include "KwsFrontend.h"

#include <cstring>

namespace {

/* 64-entry quarter-wave? Full 64-entry Q15 sine table for 256-point FFT twiddles + Hann + DCT. */
static const int16_t kSin64Q15[64] = {
        0,   3212,   6393,   9512,  12539,  15446,  18204,  20787,
    23170,  25329,  27245,  28898,  30273,  31356,  32137,  32609,
    32767,  32609,  32137,  31356,  30273,  28898,  27245,  25329,
    23170,  20787,  18204,  15446,  12539,   9512,   6393,   3212,
        0,  -3212,  -6393,  -9512, -12539, -15446, -18204, -20787,
   -23170, -25329, -27245, -28898, -30273, -31356, -32137, -32609,
   -32767, -32609, -32137, -31356, -30273, -28898, -27245, -25329,
   -23170, -20787, -18204, -15446, -12539,  -9512,  -6393,  -3212,
};

/* Q15 sine for angle = (idx / 256) * 2*pi using linear interpolation over kSin64Q15. */
static int16_t sin256_q15(uint32_t idx256)
{
    idx256 &= 255U;
    uint32_t i0 = idx256 >> 2;
    uint32_t i1 = (i0 + 1U) & 63U;
    uint32_t frac = idx256 & 3U;
    int32_t s0 = kSin64Q15[i0];
    int32_t s1 = kSin64Q15[i1];
    return (int16_t)(s0 + (((s1 - s0) * (int32_t)frac) >> 2));
}

static int16_t cos256_q15(uint32_t idx256)
{
    return sin256_q15(idx256 + 64U);
}

static uint32_t isqrt_u64(uint64_t x)
{
    uint64_t res = 0U;
    uint64_t bit = 1ULL << 62;
    while (bit > x) {
        bit >>= 2;
    }
    while (bit != 0U) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

/* Fast integer log2(x) in Q8 (i.e. returns floor(256 * log2(x))), x >= 1. */
static int16_t log2_q8_u64(uint64_t x)
{
    if (x <= 1U) {
        return 0;
    }
    int msb = 0;
    uint64_t t = x;
    while (t > 1U) {
        t >>= 1;
        msb++;
    }
    /* Fractional part via 8-bit normalized mantissa: log2(1 + f) ~= f * (1.44 - 0.44*f). */
    uint32_t frac = 0U;
    if (msb >= 8) {
        frac = (uint32_t)((x >> (msb - 8)) & 0xFFU);
    } else {
        frac = (uint32_t)((x << (8 - msb)) & 0xFFU);
    }
    /* Piecewise accurate approximation: f + (f*(256-f)) >> 10. */
    uint32_t log_frac = frac + ((frac * (256U - frac)) >> 10);
    if (log_frac > 255U) {
        log_frac = 255U;
    }
    return (int16_t)((msb << 8) + (int)log_frac);
}

/* Precomputed static tables initialized once. */
static bool     s_tables_ready = false;
static uint8_t  s_bitrev[256];
static int16_t  s_hann_q15[256];
static int16_t  s_twiddle_re[128];
static int16_t  s_twiddle_im[128];
static int16_t  s_dct_q15[KwsFeatureFrame::kNumMfcc][KwsFeatureFrame::kNumMelBins];

/*
 * 20 triangular Mel filter edges in FFT bin indices (16 kHz, 256-pt FFT -> 62.5 Hz/bin).
 * Spans ~187 Hz (bin 3) to ~6750 Hz (bin 108) with 22 edge points (lo, center, hi).
 */
static const uint8_t kMelBinEdges[KwsFeatureFrame::kNumMelBins + 2U] = {
    3, 5, 7, 9, 11, 14, 17, 20, 24, 28,
    33, 38, 44, 51, 58, 66, 75, 85, 96, 108, 120, 127
};

/* In-place 256-point Radix-2 DIT FFT (Q15 scaling by /2 per stage to prevent overflow). */
static void fft256_q15(int32_t *re, int32_t *im)
{
    for (uint32_t i = 0U; i < 256U; i++) {
        uint32_t j = s_bitrev[i];
        if (i < j) {
            int32_t tr = re[i]; re[i] = re[j]; re[j] = tr;
            int32_t ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }

    for (uint32_t size = 2U; size <= 256U; size <<= 1) {
        uint32_t half = size >> 1;
        uint32_t step = 256U / size;
        for (uint32_t i = 0U; i < 256U; i += size) {
            for (uint32_t k = 0U; k < half; k++) {
                uint32_t tw_idx = k * step;
                int32_t wr = s_twiddle_re[tw_idx];
                int32_t wi = s_twiddle_im[tw_idx];

                uint32_t a = i + k;
                uint32_t b = a + half;

                int32_t tr = (int32_t)(((int64_t)re[b] * wr - (int64_t)im[b] * wi) >> 15);
                int32_t ti = (int32_t)(((int64_t)re[b] * wi + (int64_t)im[b] * wr) >> 15);

                int32_t ur = re[a];
                int32_t ui = im[a];

                re[a] = (ur + tr) >> 1;
                im[a] = (ui + ti) >> 1;
                re[b] = (ur - tr) >> 1;
                im[b] = (ui - ti) >> 1;
            }
        }
    }
}

} /* namespace */

KwsFrontend::KwsFrontend()
{
    initTablesOnce();
    reset();
}

void KwsFrontend::initTablesOnce(void)
{
    if (s_tables_ready) {
        return;
    }

    for (uint32_t i = 0U; i < 256U; i++) {
        uint8_t r = 0U;
        uint32_t v = i;
        for (int b = 0; b < 8; b++) {
            r = (uint8_t)((r << 1) | (v & 1U));
            v >>= 1;
        }
        s_bitrev[i] = r;

        /* Hann window: 0.5 * (1 - cos(2*pi*i/256)). */
        int32_t c = cos256_q15(i);
        s_hann_q15[i] = (int16_t)((32767 - c) >> 1);
    }

    for (uint32_t k = 0U; k < 128U; k++) {
        s_twiddle_re[k] = cos256_q15(k);
        s_twiddle_im[k] = (int16_t)(-sin256_q15(k));
    }

    /* DCT-II basis for c1..c12 over M=20 Mel bands: cos(pi * k * (m + 0.5) / 20). */
    for (size_t k = 0U; k < KwsFeatureFrame::kNumMfcc; k++) {
        uint32_t coeff = (uint32_t)(k + 1U); /* skip c0 for volume invariance */
        for (size_t m = 0U; m < KwsFeatureFrame::kNumMelBins; m++) {
            /* angle in 256-step full circle: 128 * coeff * (2*m + 1) / (2 * 20). */
            uint32_t idx256 = ((128U * coeff * (2U * (uint32_t)m + 1U)) + 20U) / 40U;
            s_dct_q15[k][m] = cos256_q15(idx256);
        }
    }

    s_tables_ready = true;
}

void KwsFrontend::reset(void)
{
    std::memset(ring_, 0, sizeof(ring_));
    fill_ = 0U;
    preemph_prev_ = 0;
}

void KwsFrontend::computeFrame(const int16_t *window_256, KwsFeatureFrame *out)
{
    if (window_256 == nullptr || out == nullptr) {
        return;
    }

    int32_t re[kFrameLen];
    int32_t im[kFrameLen];
    uint64_t sq_sum = 0U;
    int32_t prev = preemph_prev_;

    for (size_t i = 0U; i < kFrameLen; i++) {
        int32_t x = (int32_t)window_256[i];
        sq_sum += (uint64_t)((int64_t)x * (int64_t)x);

        /* Pre-emphasis (alpha = 0.97) + Hann window. */
        int32_t pe = x - ((prev * 31785) >> 15);
        prev = x;
        re[i] = (pe * (int32_t)s_hann_q15[i]) >> 15;
        im[i] = 0;
    }
    /* Advance pre-emphasis state by kHopLen samples so overlapping frames stay coherent. */
    preemph_prev_ = (int32_t)window_256[kHopLen - 1U];

    out->rms = isqrt_u64(sq_sum / kFrameLen);

    fft256_q15(re, im);

    uint64_t power[kFftBins];
    for (size_t b = 0U; b < kFftBins; b++) {
        int64_t r = re[b];
        int64_t q = im[b];
        power[b] = (uint64_t)(r * r + q * q);
    }

    /* 20 triangular Mel filterbanks -> Q8 log2 energy. */
    for (size_t m = 0U; m < KwsFeatureFrame::kNumMelBins; m++) {
        uint8_t lo = kMelBinEdges[m];
        uint8_t mid = kMelBinEdges[m + 1U];
        uint8_t hi = kMelBinEdges[m + 2U];
        uint64_t acc = 0U;

        if (mid > lo) {
            uint32_t span = (uint32_t)(mid - lo);
            for (uint8_t b = lo; b < mid; b++) {
                uint32_t w = (((uint32_t)(b - lo) + 1U) << 8) / span;
                acc += (power[b] * w) >> 8;
            }
        }
        acc += power[mid];
        if (hi > mid) {
            uint32_t span = (uint32_t)(hi - mid);
            for (uint8_t b = (uint8_t)(mid + 1U); b <= hi; b++) {
                uint32_t w = (((uint32_t)(hi - b) + 1U) << 8) / span;
                acc += (power[b] * w) >> 8;
            }
        }

        /* Add small floor so log2 is well-behaved on silence. */
        out->log_mel[m] = log2_q8_u64(acc + 4U);
    }

    /* DCT-II to obtain 12 volume-invariant MFCCs (c1..c12). */
    for (size_t k = 0U; k < KwsFeatureFrame::kNumMfcc; k++) {
        int64_t sum = 0;
        for (size_t m = 0U; m < KwsFeatureFrame::kNumMelBins; m++) {
            sum += (int64_t)out->log_mel[m] * (int64_t)s_dct_q15[k][m];
        }
        /* Scale down by 2^15 and normalize by 1/4 for compact int16 range. */
        int32_t val = (int32_t)(sum >> 17);
        if (val > 32767) val = 32767;
        if (val < -32768) val = -32768;
        out->mfcc[k] = (int16_t)val;
    }
}

size_t KwsFrontend::processPcm(const int16_t *pcm, size_t samples, FrameCallback cb, void *ctx)
{
    if (pcm == nullptr || samples == 0U || cb == nullptr) {
        return 0U;
    }

    size_t produced = 0U;
    size_t pos = 0U;
    KwsFeatureFrame frame;

    while (pos < samples) {
        size_t need = kFrameLen - fill_;
        size_t take = (samples - pos < need) ? (samples - pos) : need;
        std::memcpy(ring_ + fill_, pcm + pos, take * sizeof(int16_t));
        fill_ += take;
        pos += take;

        if (fill_ == kFrameLen) {
            computeFrame(ring_, &frame);
            cb(frame, ctx);
            produced++;

            /* Shift by kHopLen (160 samples = 10 ms), keeping 96 samples overlap. */
            std::memmove(ring_, ring_ + kHopLen, (kFrameLen - kHopLen) * sizeof(int16_t));
            fill_ = kFrameLen - kHopLen;
        }
    }

    return produced;
}
