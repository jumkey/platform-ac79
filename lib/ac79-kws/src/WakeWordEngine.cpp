#include "WakeWordEngine.h"

#include <cstring>

namespace {

static const uint32_t kTplMagic = 0x3153574BU; /* "KWS1" */
static const uint16_t kDtwBand  = 18U;
static const int32_t  kInfCost  = 0x3FFFFFFF;

static uint32_t crc32_compute(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0U; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static inline int32_t abs_i32(int32_t v)
{
    return (v < 0) ? -v : v;
}

struct EnrollCollector {
    int16_t  mfcc[300][DtwKwsBackend::kMfccDim];
    uint32_t rms[300];
    size_t   count;
};

static void enroll_cb(const KwsFeatureFrame &f, void *ctx)
{
    EnrollCollector *c = static_cast<EnrollCollector *>(ctx);
    if (c->count >= 300U) {
        return;
    }
    std::memcpy(c->mfcc[c->count], f.mfcc, sizeof(f.mfcc));
    c->rms[c->count] = f.rms;
    c->count++;
}

} /* namespace */

DtwKwsBackend::DtwKwsBackend()
{
    clearTemplates();
    reset();
}

void DtwKwsBackend::clearTemplates(void)
{
    std::memset(templates_, 0, sizeof(templates_));
    tpl_count_ = 0U;
}

const DtwKwsBackend::Template *DtwKwsBackend::getTemplate(size_t idx) const
{
    if (idx >= tpl_count_) {
        return nullptr;
    }
    return &templates_[idx];
}

void DtwKwsBackend::reset(void)
{
    std::memset(pre_ring_, 0, sizeof(pre_ring_));
    pre_pos_ = 0U;
    pre_fill_ = 0U;
    utt_frames_ = 0U;
    in_speech_ = false;
    silence_cnt_ = 0U;
    noise_floor_ = 180U;
    cooldown_frames_ = 0U;
}

void DtwKwsBackend::applyCmn(int16_t (*seq)[kMfccDim], uint16_t frames)
{
    if (frames == 0U) {
        return;
    }
    int32_t mean[kMfccDim] = {0};
    for (uint16_t t = 0U; t < frames; t++) {
        for (size_t d = 0U; d < kMfccDim; d++) {
            mean[d] += seq[t][d];
        }
    }
    for (size_t d = 0U; d < kMfccDim; d++) {
        mean[d] /= (int32_t)frames;
    }
    for (uint16_t t = 0U; t < frames; t++) {
        for (size_t d = 0U; d < kMfccDim; d++) {
            int32_t v = (int32_t)seq[t][d] - mean[d];
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            seq[t][d] = (int16_t)v;
        }
    }
}

int32_t DtwKwsBackend::dtwDistance(const int16_t (*a)[kMfccDim], uint16_t na,
                                   const int16_t (*b)[kMfccDim], uint16_t nb)
{
    if (na == 0U || nb == 0U) {
        return kInfCost;
    }
    /* Reject extreme length ratio (> 1.5x) early. */
    if ((uint32_t)na * 10U > (uint32_t)nb * 15U ||
        (uint32_t)nb * 10U > (uint32_t)na * 15U) {
        return kInfCost;
    }

    int32_t prev[kMaxFrames + 1U];
    int32_t curr[kMaxFrames + 1U];
    for (uint16_t j = 0U; j <= nb; j++) {
        prev[j] = kInfCost;
    }
    prev[0] = 0;

    uint16_t band = kDtwBand;
    uint16_t diff_len = (na > nb) ? (uint16_t)(na - nb) : (uint16_t)(nb - na);
    if (band < (uint16_t)(diff_len + 6U)) {
        band = (uint16_t)(diff_len + 6U);
    }

    for (uint16_t i = 1U; i <= na; i++) {
        for (uint16_t j = 0U; j <= nb; j++) {
            curr[j] = kInfCost;
        }
        uint16_t center = (uint16_t)(((uint32_t)i * nb) / na);
        uint16_t j_lo = (center > band) ? (uint16_t)(center - band) : 1U;
        uint16_t j_hi = (uint16_t)(center + band);
        if (j_lo < 1U) j_lo = 1U;
        if (j_hi > nb) j_hi = nb;

        const int16_t *va = a[i - 1U];
        for (uint16_t j = j_lo; j <= j_hi; j++) {
            const int16_t *vb = b[j - 1U];
            int32_t cost = 0;
            for (size_t d = 0U; d < kMfccDim; d++) {
                cost += abs_i32((int32_t)va[d] - (int32_t)vb[d]);
            }
            int32_t best_prev = prev[j - 1U];
            if (prev[j] < best_prev) {
                best_prev = prev[j];
            }
            if (curr[j - 1U] < best_prev) {
                best_prev = curr[j - 1U];
            }
            if (best_prev < kInfCost) {
                curr[j] = best_prev + cost;
            }
        }
        std::memcpy(prev, curr, (nb + 1U) * sizeof(int32_t));
    }

    if (prev[nb] >= kInfCost) {
        return kInfCost;
    }
    /* Normalize by path length (na + nb) / 2 so scores are length-independent. */
    return (prev[nb] * 2) / (int32_t)(na + nb);
}

int32_t DtwKwsBackend::matchUtterance(const int16_t (*utt)[kMfccDim], uint16_t frames,
                                      int8_t *best_id) const
{
    int32_t best = kInfCost;
    int8_t  id = -1;
    for (size_t t = 0U; t < tpl_count_; t++) {
        int32_t d = dtwDistance(utt, frames, templates_[t].mfcc, templates_[t].frames);
        if (d < best) {
            best = d;
            id = (int8_t)t;
        }
    }
    if (best_id != nullptr) {
        *best_id = id;
    }
    return best;
}

bool DtwKwsBackend::enrollFromPcm(const int16_t *pcm, size_t samples, int *out_frames)
{
    if (pcm == nullptr || samples < KwsFrontend::kFrameLen || tpl_count_ >= kMaxTemplates) {
        return false;
    }

    EnrollCollector *col = new EnrollCollector();
    if (col == nullptr) {
        return false;
    }
    col->count = 0U;

    KwsFrontend fe;
    fe.processPcm(pcm, samples, enroll_cb, col);

    if (col->count < kMinFrames) {
        delete col;
        return false;
    }

    /* Find peak RMS and trim leading/trailing silence at 18% of peak (min 250). */
    uint32_t peak_rms = 0U;
    for (size_t i = 0U; i < col->count; i++) {
        if (col->rms[i] > peak_rms) {
            peak_rms = col->rms[i];
        }
    }
    if (peak_rms < 350U) {
        delete col;
        return false;
    }

    uint32_t thr = (peak_rms * 18U) / 100U;
    if (thr < 250U) {
        thr = 250U;
    }

    size_t start = col->count;
    size_t end = 0U;
    for (size_t i = 0U; i < col->count; i++) {
        if (col->rms[i] >= thr) {
            if (start == col->count) {
                start = i;
            }
            end = i;
        }
    }
    if (start >= col->count || end <= start) {
        delete col;
        return false;
    }

    /* Include small margin (4 frames = 40 ms) around detected speech edges. */
    if (start > 4U) start -= 4U; else start = 0U;
    if (end + 4U < col->count) end += 4U; else end = col->count - 1U;

    size_t len = (end - start) + 1U;
    if (len < kMinFrames) {
        delete col;
        return false;
    }
    if (len > kMaxFrames) {
        len = kMaxFrames;
    }

    Template &dst = templates_[tpl_count_];
    dst.frames = (uint16_t)len;
    for (size_t i = 0U; i < len; i++) {
        std::memcpy(dst.mfcc[i], col->mfcc[start + i], sizeof(dst.mfcc[0]));
    }
    applyCmn(dst.mfcc, dst.frames);
    tpl_count_++;

    if (out_frames != nullptr) {
        *out_frames = (int)len;
    }
    delete col;
    return true;
}

size_t DtwKwsBackend::serializeTemplate(size_t idx, uint8_t *buf, size_t cap) const
{
    if (idx >= tpl_count_ || buf == nullptr) {
        return 0U;
    }
    const Template &t = templates_[idx];
    size_t payload_bytes = (size_t)t.frames * kMfccDim * sizeof(int16_t);
    size_t total_bytes = 12U + payload_bytes; /* magic(4) + frames(2) + dim(2) + crc32(4) + data */
    if (cap < total_bytes) {
        return 0U;
    }

    uint32_t magic = kTplMagic;
    uint16_t frames = t.frames;
    uint16_t dim = (uint16_t)kMfccDim;
    std::memcpy(buf + 0U, &magic, 4U);
    std::memcpy(buf + 4U, &frames, 2U);
    std::memcpy(buf + 6U, &dim, 2U);
    std::memcpy(buf + 12U, t.mfcc, payload_bytes);
    uint32_t crc = crc32_compute(buf + 12U, payload_bytes);
    std::memcpy(buf + 8U, &crc, 4U);
    return total_bytes;
}

bool DtwKwsBackend::deserializeAndAddTemplate(const uint8_t *buf, size_t len)
{
    if (buf == nullptr || len < 12U || tpl_count_ >= kMaxTemplates) {
        return false;
    }
    uint32_t magic = 0U;
    uint16_t frames = 0U;
    uint16_t dim = 0U;
    uint32_t crc_expected = 0U;
    std::memcpy(&magic, buf + 0U, 4U);
    std::memcpy(&frames, buf + 4U, 2U);
    std::memcpy(&dim, buf + 6U, 2U);
    std::memcpy(&crc_expected, buf + 8U, 4U);

    if (magic != kTplMagic || dim != kMfccDim || frames < kMinFrames || frames > kMaxFrames) {
        return false;
    }
    size_t payload_bytes = (size_t)frames * kMfccDim * sizeof(int16_t);
    if (len < 12U + payload_bytes) {
        return false;
    }
    uint32_t crc_actual = crc32_compute(buf + 12U, payload_bytes);
    if (crc_actual != crc_expected) {
        return false;
    }

    Template &dst = templates_[tpl_count_];
    dst.frames = frames;
    std::memcpy(dst.mfcc, buf + 12U, payload_bytes);
    tpl_count_++;
    return true;
}

bool DtwKwsBackend::feedFeature(const KwsFeatureFrame &frame, KwsDetectionResult *out)
{
    if (out != nullptr) {
        out->detected = false;
        out->template_id = -1;
        out->distance = 0;
        out->threshold = threshold_;
        out->speech_frames = 0U;
    }

    if (tpl_count_ == 0U) {
        return false;
    }

    if (cooldown_frames_ > 0U) {
        cooldown_frames_--;
        return false;
    }

    uint32_t start_thr = (noise_floor_ * 3U);
    if (start_thr < 450U) {
        start_thr = 450U;
    }
    uint32_t keep_thr = (noise_floor_ * 2U);
    if (keep_thr < 300U) {
        keep_thr = 300U;
    }

    if (!in_speech_) {
        /* Update slow adaptive noise floor on quiet frames. */
        if (frame.rms < start_thr) {
            noise_floor_ = ((noise_floor_ * 31U) + frame.rms) >> 5;
            if (noise_floor_ < 80U) noise_floor_ = 80U;
            if (noise_floor_ > 1500U) noise_floor_ = 1500U;
        }

        /* Save frame in pre-roll ring buffer. */
        std::memcpy(pre_ring_[pre_pos_], frame.mfcc, sizeof(frame.mfcc));
        pre_pos_ = (uint16_t)((pre_pos_ + 1U) % kPreRoll);
        if (pre_fill_ < kPreRoll) {
            pre_fill_++;
        }

        if (frame.rms >= start_thr) {
            /* Copy pre-roll into utterance buffer and enter speech capture. */
            utt_frames_ = 0U;
            uint16_t start_idx = (pre_fill_ == kPreRoll) ? pre_pos_ : 0U;
            for (uint16_t i = 0U; i < pre_fill_ && utt_frames_ < kMaxFrames; i++) {
                uint16_t idx = (uint16_t)((start_idx + i) % kPreRoll);
                std::memcpy(utt_buf_[utt_frames_++], pre_ring_[idx], sizeof(frame.mfcc));
            }
            in_speech_ = true;
            silence_cnt_ = 0U;
        }
        return false;
    }

    /* Currently capturing an utterance. */
    if (utt_frames_ < kMaxFrames) {
        std::memcpy(utt_buf_[utt_frames_++], frame.mfcc, sizeof(frame.mfcc));
    }

    if (frame.rms < keep_thr) {
        silence_cnt_++;
    } else {
        silence_cnt_ = 0U;
    }

    bool finalize = (silence_cnt_ >= kEndSilence) || (utt_frames_ >= kMaxFrames);
    if (!finalize) {
        return false;
    }

    /* Trim trailing silence frames except a 4-frame margin. */
    uint16_t trim = (silence_cnt_ > 4U) ? (uint16_t)(silence_cnt_ - 4U) : 0U;
    uint16_t valid_frames = (utt_frames_ > trim) ? (uint16_t)(utt_frames_ - trim) : 0U;

    in_speech_ = false;
    utt_frames_ = 0U;
    silence_cnt_ = 0U;
    pre_fill_ = 0U;
    pre_pos_ = 0U;

    if (valid_frames < kMinFrames) {
        return false;
    }

    applyCmn(utt_buf_, valid_frames);

    int8_t best_id = -1;
    int32_t dist = matchUtterance(utt_buf_, valid_frames, &best_id);

    if (out != nullptr) {
        out->template_id = best_id;
        out->distance = dist;
        out->threshold = threshold_;
        out->speech_frames = valid_frames;
        out->detected = (best_id >= 0 && dist <= threshold_);
    }

    if (best_id >= 0 && dist <= threshold_) {
        cooldown_frames_ = 80U; /* 800 ms refractory period */
        return true;
    }
    return false;
}

bool WakeWordEngine::begin(KwsBackend *custom_backend)
{
    backend_ = (custom_backend != nullptr) ? custom_backend : &dtw_backend_;
    reset();
    return true;
}

void WakeWordEngine::reset(void)
{
    frontend_.reset();
    if (backend_ != nullptr) {
        backend_->reset();
    }
    triggered_in_block_ = false;
    new_eval_ = false;
}

bool WakeWordEngine::isArmed(void) const
{
    return (backend_ != nullptr) && backend_->isArmed();
}

const char *WakeWordEngine::backendName(void) const
{
    return (backend_ != nullptr) ? backend_->name() : "none";
}

void WakeWordEngine::onFeatureFrame(const KwsFeatureFrame &frame, void *ctx)
{
    WakeWordEngine *self = static_cast<WakeWordEngine *>(ctx);
    if (self->backend_ == nullptr) {
        return;
    }
    KwsDetectionResult res;
    bool hit = self->backend_->feedFeature(frame, &res);
    if (res.speech_frames > 0U) {
        self->last_eval_ = res;
        self->new_eval_ = true;
    }
    if (hit) {
        self->last_result_ = res;
        self->triggered_in_block_ = true;
    }
}

bool WakeWordEngine::feedPcm(const int16_t *pcm, size_t samples)
{
    if (backend_ == nullptr || pcm == nullptr || samples == 0U) {
        return false;
    }
    triggered_in_block_ = false;
    frontend_.processPcm(pcm, samples, onFeatureFrame, this);
    return triggered_in_block_;
}
