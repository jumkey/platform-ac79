#ifndef AC79_LIB_KWS_FRONTEND_H
#define AC79_LIB_KWS_FRONTEND_H

#include <stddef.h>
#include <stdint.h>

/**
 * Shared 16 kHz fixed-point audio feature frontend (10 ms hop, 16 ms / 256-sample FFT).
 * Produces both:
 *   - 20-band Q8 log-Mel energies (suitable for future int8 neural KWS backends)
 *   - 12 volume-invariant MFCC coefficients c1..c12 (used by the built-in DTW backend)
 *   - Frame RMS energy for fast VAD / speech endpointing
 *
 * Pure integer / Q15 fixed-point implementation: zero libm / floating-point dependencies.
 */
struct KwsFeatureFrame {
    static constexpr size_t kNumMelBins = 20U;
    static constexpr size_t kNumMfcc    = 12U;

    int16_t  log_mel[kNumMelBins]; /* Q8 log2 energy per Mel band */
    int16_t  mfcc[kNumMfcc];       /* c1..c12 cepstral coefficients (volume-invariant) */
    uint32_t rms;                  /* Frame RMS amplitude (0..32767) */
};

class KwsFrontend {
public:
    static constexpr size_t kSampleRate = 16000U;
    static constexpr size_t kFrameLen   = 256U; /* 16 ms FFT window */
    static constexpr size_t kHopLen     = 160U; /* 10 ms hop */
    static constexpr size_t kFftBins    = (kFrameLen / 2U) + 1U;

    KwsFrontend();
    void reset(void);

    /**
     * Feed arbitrary-length 16 kHz mono PCM and invoke callback for every 10 ms feature frame.
     * Returns the number of feature frames produced.
     */
    typedef void (*FrameCallback)(const KwsFeatureFrame &frame, void *ctx);
    size_t processPcm(const int16_t *pcm, size_t samples, FrameCallback cb, void *ctx);

    /** Compute one feature frame directly from a 256-sample window. */
    void computeFrame(const int16_t *window_256, KwsFeatureFrame *out);

private:
    void initTablesOnce(void);

    int16_t ring_[kFrameLen];
    size_t  fill_ = 0U;
    int32_t preemph_prev_ = 0;
};

#endif /* AC79_LIB_KWS_FRONTEND_H */
