#include "AcousticEchoCanceller.h"

#include <cstdlib>
#include <cstring>

static uint32_t aec_isqrt_u64(uint64_t x)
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

/* Integer approximation of 20 * log10(num / den) in dB for diagnostics. */
static int32_t approx_db_ratio(uint32_t num, uint32_t den)
{
    if (den == 0U || num == 0U) {
        return 0;
    }
    uint64_t ratio_q8 = ((uint64_t)num << 8) / (uint64_t)den;
    if (ratio_q8 == 0U) {
        return -48;
    }
    int32_t msb = 0;
    uint64_t tmp = ratio_q8;
    while (tmp > 1U) {
        tmp >>= 1;
        msb++;
    }
    uint64_t base = 1ULL << msb;
    int32_t frac_q8 = (int32_t)(((ratio_q8 - base) << 8) / base);
    int32_t log2_q8 = ((msb - 8) << 8) + frac_q8;
    /* 6.0206 dB per octave => (log2_q8 * 1541) >> 16 */
    return (log2_q8 * 1541) >> 16;
}

static inline int16_t clamp_s16(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

AcousticEchoCanceller::~AcousticEchoCanceller()
{
    end();
}

bool AcousticEchoCanceller::begin(uint16_t filter_taps, bool enable_nlp)
{
    end();
    if (filter_taps < 64U) {
        filter_taps = 64U;
    }
    if (filter_taps > 512U) {
        filter_taps = 512U;
    }

    weights_ = static_cast<int32_t *>(std::malloc((size_t)filter_taps * sizeof(int32_t)));
    ref_hist_ = static_cast<int16_t *>(std::malloc((size_t)filter_taps * 2U * sizeof(int16_t)));
    if (weights_ == nullptr || ref_hist_ == nullptr) {
        end();
        return false;
    }

    taps_ = filter_taps;
    enable_nlp_ = enable_nlp;
    reset();
    return true;
}

void AcousticEchoCanceller::end(void)
{
    if (weights_ != nullptr) {
        std::free(weights_);
        weights_ = nullptr;
    }
    if (ref_hist_ != nullptr) {
        std::free(ref_hist_);
        ref_hist_ = nullptr;
    }
    taps_ = 0U;
}

void AcousticEchoCanceller::reset(void)
{
    if (weights_ != nullptr) {
        std::memset(weights_, 0, (size_t)taps_ * sizeof(int32_t));
    }
    if (ref_hist_ != nullptr) {
        std::memset(ref_hist_, 0, (size_t)taps_ * 2U * sizeof(int16_t));
    }
    hist_pos_ = 0U;
    mic_hp_z1_ = 0;
    mic_hp_z2_ = 0;
    ref_hp_z1_ = 0;
    ref_hp_z2_ = 0;
    ref_energy_ = 0U;
    nlp_gain_q15_ = 32768;
    resetStats();
}

void AcousticEchoCanceller::resetStats(void)
{
    std::memset(&stats_, 0, sizeof(stats_));
}

void AcousticEchoCanceller::process(const int16_t *mic_in, const int16_t *ref_in,
                                    int16_t *pcm_out, size_t samples)
{
    if (mic_in == nullptr || ref_in == nullptr || pcm_out == nullptr || samples == 0U) {
        return;
    }
    if (weights_ == nullptr || ref_hist_ == nullptr || taps_ == 0U) {
        if (pcm_out != mic_in) {
            std::memcpy(pcm_out, mic_in, samples * sizeof(int16_t));
        }
        return;
    }

    const uint16_t N = taps_;
    const uint64_t reg_eps = 2000000ULL;
    const uint64_t ref_active_thresh = (uint64_t)N * 10000ULL;
    /* 2nd-order Butterworth HPF @ fc=220 Hz, fs=16 kHz in Q14 (rejects 50 Hz hum by ~25 dB). */
    const int32_t kHpB0 = 15413;
    const int32_t kHpB1 = -30826;
    const int32_t kHpB2 = 15413;
    const int32_t kHpA1 = -30768;
    const int32_t kHpA2 = 14500;

    uint64_t mic_sq = 0U;
    uint64_t ref_sq = 0U;
    uint64_t err_sq = 0U;
    uint64_t out_sq = 0U;
    uint32_t ref_clips = 0U;

    for (size_t s = 0U; s < samples; s++) {
        int32_t raw_r = (int32_t)ref_in[s];
        if (raw_r >= 32000 || raw_r <= -32000) {
            ref_clips++;
        }

        /* 1. 2nd-order Butterworth HPF (~220 Hz @ 16 kHz, Q14 DF2T, zero DC bias). */
        int64_t xm = (int64_t)mic_in[s];
        int64_t ym_q14 = (int64_t)kHpB0 * xm + mic_hp_z1_;
        mic_hp_z1_ = (int64_t)kHpB1 * xm - (((int64_t)kHpA1 * ym_q14 + 8192LL) >> 14) + mic_hp_z2_;
        mic_hp_z2_ = (int64_t)kHpB2 * xm - (((int64_t)kHpA2 * ym_q14 + 8192LL) >> 14);
        int16_t d = clamp_s16((int32_t)((ym_q14 + 8192LL) >> 14));

        int64_t xr = (int64_t)raw_r;
        int64_t yr_q14 = (int64_t)kHpB0 * xr + ref_hp_z1_;
        ref_hp_z1_ = (int64_t)kHpB1 * xr - (((int64_t)kHpA1 * yr_q14 + 8192LL) >> 14) + ref_hp_z2_;
        ref_hp_z2_ = (int64_t)kHpB2 * xr - (((int64_t)kHpA2 * yr_q14 + 8192LL) >> 14);
        int16_t x = clamp_s16((int32_t)((yr_q14 + 8192LL) >> 14));

        mic_sq += (uint64_t)((int32_t)d * (int32_t)d);
        ref_sq += (uint64_t)((int32_t)x * (int32_t)x);

        /* 2. Push new reference sample into mirrored circular buffer (O(1) energy). */
        uint16_t write_idx = (hist_pos_ == 0U) ? (uint16_t)(N - 1U) : (uint16_t)(hist_pos_ - 1U);
        int32_t old_x = (int32_t)ref_hist_[write_idx];
        uint64_t old_sq = (uint64_t)(old_x * old_x);
        uint64_t new_sq = (uint64_t)((int32_t)x * (int32_t)x);
        if (ref_energy_ >= old_sq) {
            ref_energy_ -= old_sq;
        } else {
            ref_energy_ = 0U;
        }
        ref_energy_ += new_sq;

        ref_hist_[write_idx] = x;
        ref_hist_[write_idx + N] = x;
        hist_pos_ = write_idx;

        const int16_t *x_vec = &ref_hist_[hist_pos_];
        int32_t *w_vec = weights_;

        /* 3. Predict echo y_hat = round(sum(w_q23[k] * x[n - k]) / 2^23). */
        int64_t acc = 0;
        for (uint16_t k = 0U; k < N; k++) {
            acc += (int64_t)w_vec[k] * (int32_t)x_vec[k];
        }
        int32_t y_hat = (int32_t)((acc + (1LL << 22)) >> 23);
        int32_t err = (int32_t)d - y_hat;
        int16_t e16 = clamp_s16(err);
        err_sq += (uint64_t)((int32_t)e16 * (int32_t)e16);

        /*
         * 4. Double-Talk Detector (DTD) + rounded Q23 NLMS weight update (mu = 0.25):
         *    Pure 32-bit divide & 32-bit multiply (zero __divdi3 / 64-bit mul in hot loop).
         */
        if (ref_energy_ > ref_active_thresh) {
            int32_t abs_d = (d < 0) ? -(int32_t)d : (int32_t)d;
            int32_t abs_e = (err < 0) ? -err : err;
            int32_t abs_y = (y_hat < 0) ? -y_hat : y_hat;
            bool likely_dt = (abs_d > 1200) && (abs_e > abs_y + 1500) &&
                             ((uint64_t)(abs_d * abs_d) * (uint64_t)N > ref_energy_ * 4ULL);

            if (!likely_dt) {
                int32_t denom_s16 = (int32_t)((ref_energy_ + reg_eps) >> 16);
                int32_t step32 = ((int32_t)e16 << 15) / denom_s16;
                if (step32 > 65000) step32 = 65000;
                if (step32 < -65000) step32 = -65000;

                if (step32 != 0) {
                    for (uint16_t k = 0U; k < N; k++) {
                        int32_t dw = (step32 * (int32_t)x_vec[k] + 512) >> 10;
                        int32_t w = w_vec[k] + dw;
                        if (w > 16777215) w = 16777215;
                        if (w < -16777215) w = -16777215;
                        w_vec[k] = w;
                    }
                }
            }
        }

        pcm_out[s] = e16;
    }

    uint32_t mic_rms = aec_isqrt_u64(mic_sq / samples);
    uint32_t ref_rms = aec_isqrt_u64(ref_sq / samples);
    uint32_t err_rms = aec_isqrt_u64(err_sq / samples);

    /*
     * 5. Optional post-filter Nonlinear Residual Echo Suppressor (NLP):
     *    Attenuates residual nonlinear distortion when far-end is loud and
     *    linear cancellation already achieved strong reduction (single-talk).
     */
    bool frame_dt = false;
    if (enable_nlp_) {
        int32_t target_gain_q15 = 32768; /* 1.0 */
        if (ref_rms > 150U) {
            if (err_rms * 2U < mic_rms && err_rms < 1200U) {
                /* Strong linear cancellation -> mostly residual echo, suppress to -14 dB. */
                target_gain_q15 = 6553;
            } else if (err_rms * 3U < mic_rms * 2U && err_rms < 1800U) {
                /* Moderate residual -> gentle -6 dB attenuation. */
                target_gain_q15 = 16384;
            } else if (mic_rms > 800U) {
                /* Near-end double-talk -> keep unity gain so user barge-in stays clear. */
                frame_dt = true;
                target_gain_q15 = 32768;
            }
        }

        for (size_t s = 0U; s < samples; s++) {
            nlp_gain_q15_ += (target_gain_q15 - nlp_gain_q15_) >> 4;
            int32_t v = ((int32_t)pcm_out[s] * nlp_gain_q15_) >> 15;
            int16_t o16 = clamp_s16(v);
            pcm_out[s] = o16;
            out_sq += (uint64_t)((int64_t)o16 * (int64_t)o16);
        }
    } else {
        out_sq = err_sq;
    }

    uint32_t out_rms = aec_isqrt_u64(out_sq / samples);
    stats_.frames++;
    stats_.mic_rms = mic_rms;
    stats_.ref_rms = ref_rms;
    stats_.out_rms = out_rms;
    stats_.ref_clips += ref_clips;
    if (frame_dt) {
        stats_.double_talk_frames++;
    }
    stats_.erle_db = (ref_rms > 100U && out_rms > 0U) ? approx_db_ratio(mic_rms, out_rms) : 0;
}
