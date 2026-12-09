#ifndef AC79_LIB_WAKE_WORD_ENGINE_H
#define AC79_LIB_WAKE_WORD_ENGINE_H

#include "KwsFrontend.h"

#include <stddef.h>
#include <stdint.h>

struct KwsDetectionResult {
    bool     detected;
    int8_t   template_id;  /* Matched template index (0..kMaxTemplates-1), or -1 */
    int32_t  distance;     /* Lower = better match for DTW; or confidence score for neural */
    int32_t  threshold;    /* Active detection threshold */
    uint16_t speech_frames;/* Utterance length in 10 ms frames */
};

/**
 * Abstract KWS backend interface.
 * Both the built-in MFCC+DTW template matcher and future int8 neural KWS engines
 * (e.g. microWakeWord / DS-CNN) implement this interface.
 */
class KwsBackend {
public:
    virtual ~KwsBackend() = default;
    virtual const char *name(void) const = 0;
    virtual void reset(void) = 0;
    virtual bool isArmed(void) const = 0;
    virtual bool feedFeature(const KwsFeatureFrame &frame, KwsDetectionResult *out) = 0;
};

/**
 * Built-in open-source MFCC + Sakoe-Chiba banded DTW wake-word backend.
 * - Supports up to 4 enrolled templates (1.2 s max each)
 * - Automatic adaptive noise-floor VAD + speech endpointing
 * - Per-utterance Cepstral Mean Normalization (CMN) for room/mic invariance
 * - Binary serialization (magic + CRC32) for LittleFS persistence
 */
class DtwKwsBackend : public KwsBackend {
public:
    static constexpr size_t kMaxTemplates = 4U;
    static constexpr size_t kMaxFrames    = 120U; /* 1.2 s @ 10 ms hop */
    static constexpr size_t kMinFrames    = 28U;  /* 280 ms minimum utterance */
    static constexpr size_t kPreRoll      = 12U;  /* 120 ms pre-roll before VAD trigger */
    static constexpr size_t kEndSilence   = 22U;  /* 220 ms trailing silence to finalize */
    static constexpr size_t kMfccDim      = KwsFeatureFrame::kNumMfcc;

    struct Template {
        uint16_t frames;
        int16_t  mfcc[kMaxFrames][kMfccDim];
    };

    DtwKwsBackend();
    ~DtwKwsBackend() override = default;

    const char *name(void) const override { return "mfcc-dtw"; }
    void reset(void) override;
    bool isArmed(void) const override { return tpl_count_ > 0U; }
    bool feedFeature(const KwsFeatureFrame &frame, KwsDetectionResult *out) override;

    void clearTemplates(void);
    size_t templateCount(void) const { return tpl_count_; }
    const Template *getTemplate(size_t idx) const;

    /** Enroll a template from raw 16 kHz mono PCM (e.g. 1.5~2.5 s recording). */
    bool enrollFromPcm(const int16_t *pcm, size_t samples, int *out_frames = nullptr);

    /** Serialize / deserialize a single template for LittleFS storage. */
    size_t serializeTemplate(size_t idx, uint8_t *buf, size_t cap) const;
    bool   deserializeAndAddTemplate(const uint8_t *buf, size_t len);

    void    setThreshold(int32_t max_dist) { threshold_ = max_dist; }
    int32_t threshold(void) const { return threshold_; }
    uint32_t noiseFloorRms(void) const { return noise_floor_; }

    /** Score an already-extracted utterance against all stored templates. */
    int32_t matchUtterance(const int16_t (*utt)[kMfccDim], uint16_t frames, int8_t *best_id) const;

private:
    static void applyCmn(int16_t (*seq)[kMfccDim], uint16_t frames);
    static int32_t dtwDistance(const int16_t (*a)[kMfccDim], uint16_t na,
                               const int16_t (*b)[kMfccDim], uint16_t nb);

    Template templates_[kMaxTemplates];
    size_t   tpl_count_ = 0U;

    /* Streaming VAD & utterance capture state. */
    int16_t  pre_ring_[kPreRoll][kMfccDim];
    uint16_t pre_pos_ = 0U;
    uint16_t pre_fill_ = 0U;

    int16_t  utt_buf_[kMaxFrames][kMfccDim];
    uint16_t utt_frames_ = 0U;
    bool     in_speech_ = false;
    uint16_t silence_cnt_ = 0U;
    uint32_t noise_floor_ = 180U;
    uint16_t cooldown_frames_ = 0U;
    int32_t  threshold_ = 4800; /* Tuned average L1 distance per frame over 12 MFCCs */
};

/**
 * High-level WakeWordEngine facade used by XiaozhiClient and application code.
 * Owns the shared KwsFrontend and dispatches 10 ms feature frames to the active KwsBackend.
 */
class WakeWordEngine {
public:
    WakeWordEngine() = default;
    ~WakeWordEngine() = default;

    WakeWordEngine(const WakeWordEngine &) = delete;
    WakeWordEngine &operator=(const WakeWordEngine &) = delete;

    /** Attach a custom KwsBackend (e.g. int8 neural KWS), or nullptr for built-in MFCC+DTW. */
    bool begin(KwsBackend *custom_backend = nullptr);
    void reset(void);

    /** Feed 16 kHz mono PCM samples. Returns true if wake word triggered during this block. */
    bool feedPcm(const int16_t *pcm, size_t samples);

    bool isArmed(void) const;
    const char *backendName(void) const;
    const KwsDetectionResult &lastResult(void) const { return last_result_; }
    const KwsDetectionResult &lastEvaluated(void) const { return last_eval_; }
    bool hasNewEvaluation(void) const { return new_eval_; }
    void clearEvaluationFlag(void) { new_eval_ = false; }

    /** Convenience accessors for the built-in DTW template backend. */
    DtwKwsBackend &dtw(void) { return dtw_backend_; }
    const DtwKwsBackend &dtw(void) const { return dtw_backend_; }

private:
    static void onFeatureFrame(const KwsFeatureFrame &frame, void *ctx);

    KwsFrontend        frontend_;
    DtwKwsBackend      dtw_backend_;
    KwsBackend        *backend_ = nullptr;
    KwsDetectionResult last_result_ = { false, -1, 0, 0, 0U };
    KwsDetectionResult last_eval_   = { false, -1, 0, 0, 0U };
    bool               triggered_in_block_ = false;
    bool               new_eval_ = false;
};

#endif /* AC79_LIB_WAKE_WORD_ENGINE_H */
