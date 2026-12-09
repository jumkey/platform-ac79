#include "OpusCodec.h"
#include "Arduino.h"
#include "opus.h"

#include <cstdlib>
#include <cstring>

OpusEncoderWrapper::~OpusEncoderWrapper()
{
    end();
}

bool OpusEncoderWrapper::begin(uint32_t sample_rate, int channels,
                               int bitrate, int complexity)
{
    end();

    int sz = opus_encoder_get_size(channels);
    if (sz <= 0) {
        return false;
    }

    void *mem = std::malloc((size_t)sz);
    if (mem == nullptr) {
        return false;
    }
    std::memset(mem, 0, (size_t)sz);

    OpusEncoder *st = static_cast<OpusEncoder *>(mem);
    int err = opus_encoder_init(st, (opus_int32)sample_rate, channels,
                                OPUS_APPLICATION_VOIP);
    if (err != OPUS_OK) {
        std::free(mem);
        return false;
    }

    (void)opus_encoder_ctl(st, OPUS_SET_BITRATE((opus_int32)bitrate));
    (void)opus_encoder_ctl(st, OPUS_SET_COMPLEXITY((opus_int32)complexity));
    (void)opus_encoder_ctl(st, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    (void)opus_encoder_ctl(st, OPUS_SET_DTX(0));
    (void)opus_encoder_ctl(st, OPUS_SET_VBR(1));

    enc_ = st;
    sample_rate_ = sample_rate;
    channels_ = channels;
    return true;
}

void OpusEncoderWrapper::end(void)
{
    if (enc_ != nullptr) {
        std::free(enc_);
        enc_ = nullptr;
    }
}

void OpusEncoderWrapper::reset(void)
{
    if (enc_ != nullptr) {
        (void)opus_encoder_ctl(enc_, OPUS_RESET_STATE);
    }
}

int OpusEncoderWrapper::encode(const int16_t *pcm, int frame_samples,
                               uint8_t *out, int max_out_bytes)
{
    if (enc_ == nullptr || pcm == nullptr || out == nullptr ||
        frame_samples <= 0 || max_out_bytes <= 0) {
        return OPUS_BAD_ARG;
    }
    return (int)opus_encode(enc_, pcm, frame_samples, out, (opus_int32)max_out_bytes);
}

OpusDecoderWrapper::~OpusDecoderWrapper()
{
    end();
}

bool OpusDecoderWrapper::begin(uint32_t sample_rate, int channels)
{
    end();

    int sz = opus_decoder_get_size(channels);
    if (sz <= 0) {
        return false;
    }

    void *mem = std::malloc((size_t)sz);
    if (mem == nullptr) {
        return false;
    }
    std::memset(mem, 0, (size_t)sz);

    OpusDecoder *st = static_cast<OpusDecoder *>(mem);
    int err = opus_decoder_init(st, (opus_int32)sample_rate, channels);
    if (err != OPUS_OK) {
        std::free(mem);
        return false;
    }

    dec_ = st;
    sample_rate_ = sample_rate;
    channels_ = channels;
    return true;
}

void OpusDecoderWrapper::end(void)
{
    if (dec_ != nullptr) {
        std::free(dec_);
        dec_ = nullptr;
    }
}

void OpusDecoderWrapper::reset(void)
{
    if (dec_ != nullptr) {
        (void)opus_decoder_ctl(dec_, OPUS_RESET_STATE);
    }
}

int OpusDecoderWrapper::decode(const uint8_t *opus_data, int opus_len,
                               int16_t *pcm_out, int max_frame_samples)
{
    if (dec_ == nullptr || pcm_out == nullptr || max_frame_samples <= 0) {
        return OPUS_BAD_ARG;
    }
    return opus_decode(dec_, opus_data, (opus_int32)opus_len,
                       pcm_out, max_frame_samples, 0);
}

OpusBenchmarkResult opusRunSelfTest(void)
{
    OpusBenchmarkResult res;
    std::memset(&res, 0, sizeof(res));
    res.enc_state_bytes = (uint32_t)opus_encoder_get_size(1);
    res.dec_state_bytes = (uint32_t)opus_decoder_get_size(1);

    enum { FRAME_SAMPLES = 960, FRAME_SAMPLES_24K = 1440, MAX_PACKET = 512 };
    int16_t *pcm_in = new int16_t[FRAME_SAMPLES_24K];
    int16_t *pcm_out = new int16_t[FRAME_SAMPLES_24K];
    uint8_t *pkt = new uint8_t[MAX_PACKET];
    if (pcm_in == nullptr || pcm_out == nullptr || pkt == nullptr) {
        delete[] pcm_in;
        delete[] pcm_out;
        delete[] pkt;
        return res;
    }

    /* Synthesize a clean 500 Hz triangle/sine-like wave (32 samples/period @ 16 kHz). */
    for (int i = 0; i < FRAME_SAMPLES; i++) {
        int ph = i & 31;
        int tri = (ph < 16) ? (ph - 8) : (24 - ph);
        pcm_in[i] = (int16_t)(tri * 2000);
    }

    bool ok16 = false;
    bool ok24 = false;
    OpusEncoderWrapper enc;
    OpusDecoderWrapper dec;
    if (enc.begin(16000U, 1, 16000, 3) && dec.begin(16000U, 1)) {
        uint32_t t0 = millis();
        int enc_bytes = enc.encode(pcm_in, FRAME_SAMPLES, pkt, MAX_PACKET);
        uint32_t t1 = millis();
        res.encoded_bytes = enc_bytes;
        res.encode_ms = t1 - t0;

        if (enc_bytes > 0) {
            uint32_t t2 = millis();
            int dec_samples = dec.decode(pkt, enc_bytes, pcm_out, FRAME_SAMPLES);
            uint32_t t3 = millis();
            res.decoded_samples = dec_samples;
            res.decode_ms = t3 - t2;

            if (dec_samples == FRAME_SAMPLES) {
                int32_t peak = 0;
                for (int i = 0; i < dec_samples; i++) {
                    int32_t v = (pcm_out[i] < 0) ? -(int32_t)pcm_out[i] : (int32_t)pcm_out[i];
                    if (v > peak) {
                        peak = v;
                    }
                }
                res.peak_pcm = peak;
                ok16 = (peak > 1000);
            }
        }
    }

    /* Also verify 24 kHz Opus encode/decode path (matches Xiaozhi server TTS). */
    for (int i = 0; i < FRAME_SAMPLES_24K; i++) {
        int ph = i % 48;
        int tri = (ph < 24) ? (ph - 12) : (36 - ph);
        pcm_in[i] = (int16_t)(tri * 1300);
    }
    OpusEncoderWrapper enc24;
    OpusDecoderWrapper dec24;
    if (enc24.begin(24000U, 1, 24000, 3) && dec24.begin(24000U, 1)) {
        int enc_b24 = enc24.encode(pcm_in, FRAME_SAMPLES_24K, pkt, MAX_PACKET);
        if (enc_b24 > 0) {
            int dec_s24 = dec24.decode(pkt, enc_b24, pcm_out, FRAME_SAMPLES_24K);
            if (dec_s24 == FRAME_SAMPLES_24K) {
                int32_t peak24 = 0;
                int32_t max_step24 = 0;
                for (int i = 0; i < dec_s24; i++) {
                    int32_t v = (pcm_out[i] < 0) ? -(int32_t)pcm_out[i] : (int32_t)pcm_out[i];
                    if (v > peak24) {
                        peak24 = v;
                    }
                    if (i > 0) {
                        int32_t step = (int32_t)pcm_out[i] - (int32_t)pcm_out[i - 1];
                        if (step < 0) {
                            step = -step;
                        }
                        if (step > max_step24) {
                            max_step24 = step;
                        }
                    }
                }
                ok24 = (peak24 > 1000 && max_step24 < 16000);
            }
        }
    }

    res.ok = (ok16 && ok24);

    delete[] pcm_in;
    delete[] pcm_out;
    delete[] pkt;
    return res;
}
