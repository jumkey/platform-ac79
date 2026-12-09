#ifndef AC79_LIB_AEC_H
#define AC79_LIB_AEC_H

#include <stddef.h>
#include <stdint.h>

struct AecStats {
    uint32_t frames;
    uint32_t mic_rms;
    uint32_t ref_rms;
    uint32_t out_rms;
    int32_t  erle_db;          /* Echo Return Loss Enhancement in dB */
    uint32_t ref_clips;        /* Count of reference samples >= 32000 (check AUX3 gain!) */
    uint32_t double_talk_frames;
};

/**
 * Pure integer 2nd-order Butterworth HPF (~220 Hz @ 16 kHz, Q14 DF2T, zero DC bias).
 * Rejects 50/60 Hz mains hum by ~25 dB while preserving speech fundamentals cleanly.
 */
struct AecHpf220 {
    int64_t z1 = 0;
    int64_t z2 = 0;

    void reset(void)
    {
        z1 = 0;
        z2 = 0;
    }

    int16_t step(int16_t in)
    {
        int64_t x = (int64_t)in;
        int64_t y_q14 = 15413LL * x + z1;
        z1 = -30826LL * x - ((-30768LL * y_q14 + 8192LL) >> 14) + z2;
        z2 =  15413LL * x - (( 14500LL * y_q14 + 8192LL) >> 14);
        int32_t y = (int32_t)((y_q14 + 8192LL) >> 14);
        if (y > 32767) return 32767;
        if (y < -32768) return -32768;
        return (int16_t)y;
    }

    void process(int16_t *pcm, size_t n)
    {
        for (size_t i = 0U; i < n; i++) {
            pcm[i] = step(pcm[i]);
        }
    }
};

/**
 * Pure fixed-point Acoustic Echo Canceller (Q15 NLMS + Double-Talk Detector + NLP).
 * Zero floating-point / libm dependencies; safe for 320 MHz PI32v2 Clang 4.0.1.
 *
 * Default filter length: 256 taps (16 ms @ 16 kHz), configurable up to 512 taps (32 ms).
 */
class AcousticEchoCanceller {
public:
    AcousticEchoCanceller() = default;
    ~AcousticEchoCanceller();

    AcousticEchoCanceller(const AcousticEchoCanceller &) = delete;
    AcousticEchoCanceller &operator=(const AcousticEchoCanceller &) = delete;

    bool begin(uint16_t filter_taps = 256U, bool enable_nlp = true);
    void end(void);
    void reset(void);

    /**
     * Process one block of 16 kHz mono PCM (e.g. 160 or 320 samples).
     *   mic_in  : near-end microphone signal d(n)
     *   ref_in  : far-end hardware loopback reference x(n) (e.g. AUX3 / PH4)
     *   pcm_out : echo-cancelled output e(n) (may alias mic_in)
     */
    void process(const int16_t *mic_in, const int16_t *ref_in,
                 int16_t *pcm_out, size_t samples);

    bool isReady(void) const { return weights_ != nullptr; }
    uint16_t filterTaps(void) const { return taps_; }
    const AecStats &stats(void) const { return stats_; }
    void resetStats(void);

private:
    /* Q15 adaptive filter weights and circular reference delay line (heap-allocated). */
    int32_t *weights_ = nullptr;   /* Q15 stored in int32_t for wide headroom */
    int16_t *ref_hist_ = nullptr;  /* 2x taps_ mirrored buffer for contiguous dot product */
    uint16_t taps_ = 0U;
    uint16_t hist_pos_ = 0U;
    bool enable_nlp_ = true;

    /* Per-channel 2nd-order Butterworth HPF DF2T states (~220 Hz @ 16 kHz, Q14). */
    int64_t mic_hp_z1_ = 0;
    int64_t mic_hp_z2_ = 0;
    int64_t ref_hp_z1_ = 0;
    int64_t ref_hp_z2_ = 0;

    /* Running reference energy & NLP smooth gain (Q15: 32768 = 1.0). */
    uint64_t ref_energy_ = 0U;
    int32_t nlp_gain_q15_ = 32768;

    AecStats stats_ = {0};
};

#endif /* AC79_LIB_AEC_H */
