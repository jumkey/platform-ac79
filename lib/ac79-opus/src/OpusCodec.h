#ifndef AC79_CORE_OPUSCODEC_H
#define AC79_CORE_OPUSCODEC_H

#include <stddef.h>
#include <stdint.h>

struct OpusEncoder;
struct OpusDecoder;

/**
 * Fixed-point libopus (BSD-3-Clause) encoder wrapper for 16 kHz mono voice.
 * State is heap-allocated (SDRAM) to keep FreeRTOS task stacks lean.
 */
class OpusEncoderWrapper {
public:
    OpusEncoderWrapper() = default;
    ~OpusEncoderWrapper();

    OpusEncoderWrapper(const OpusEncoderWrapper &) = delete;
    OpusEncoderWrapper &operator=(const OpusEncoderWrapper &) = delete;

    bool begin(uint32_t sample_rate = 16000U, int channels = 1,
               int bitrate = 16000, int complexity = 3);
    void end(void);
    void reset(void);

    /**
     * Encode one PCM frame (e.g. 960 samples = 60 ms @ 16 kHz) into Opus packet.
     * Returns encoded byte count (> 0) on success, <= 0 on error.
     */
    int encode(const int16_t *pcm, int frame_samples,
               uint8_t *out, int max_out_bytes);

    bool isReady(void) const { return enc_ != nullptr; }
    uint32_t sampleRate(void) const { return sample_rate_; }
    int channels(void) const { return channels_; }

private:
    OpusEncoder *enc_ = nullptr;
    uint32_t sample_rate_ = 16000U;
    int channels_ = 1;
};

/**
 * Fixed-point libopus (BSD-3-Clause) decoder wrapper supporting dynamic
 * server sample rates (16 kHz / 24 kHz mono).
 */
class OpusDecoderWrapper {
public:
    OpusDecoderWrapper() = default;
    ~OpusDecoderWrapper();

    OpusDecoderWrapper(const OpusDecoderWrapper &) = delete;
    OpusDecoderWrapper &operator=(const OpusDecoderWrapper &) = delete;

    bool begin(uint32_t sample_rate = 16000U, int channels = 1);
    void end(void);
    void reset(void);

    /**
     * Decode one Opus packet into 16-bit PCM. Pass opus_data = nullptr for PLC.
     * Returns decoded samples per channel (> 0) on success, < 0 on error.
     */
    int decode(const uint8_t *opus_data, int opus_len,
               int16_t *pcm_out, int max_frame_samples);

    bool isReady(void) const { return dec_ != nullptr; }
    uint32_t sampleRate(void) const { return sample_rate_; }
    int channels(void) const { return channels_; }

private:
    OpusDecoder *dec_ = nullptr;
    uint32_t sample_rate_ = 16000U;
    int channels_ = 1;
};

struct OpusBenchmarkResult {
    bool ok;
    int encoded_bytes;
    int decoded_samples;
    uint32_t encode_ms;
    uint32_t decode_ms;
    int32_t peak_pcm;
    uint32_t enc_state_bytes;
    uint32_t dec_state_bytes;
};

/**
 * Run a 60 ms (960 samples @ 16 kHz) fixed-point encode + decode loopback self-test.
 */
OpusBenchmarkResult opusRunSelfTest(void);

#endif /* AC79_CORE_OPUSCODEC_H */
