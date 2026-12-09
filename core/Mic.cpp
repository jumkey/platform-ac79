#include "Mic.h"
#include "audio_codec.h"

MicClass Mic;

bool MicClass::begin(uint32_t sample_rate)
{
    if (active_) {
        if (audio_adc_is_aec_mode()) {
            end();
        } else {
            audio_adc_flush();
            return true;
        }
    }
    if (audio_adc_open(sample_rate) != 0) {
        return false;
    }
    active_ = true;
    return true;
}

bool MicClass::beginWithRef(uint32_t sample_rate)
{
    if (active_) {
        if (!audio_adc_is_aec_mode()) {
            end();
        } else {
            audio_adc_flush();
            return true;
        }
    }
    if (audio_adc_open_aec(sample_rate) != 0) {
        return false;
    }
    active_ = true;
    return true;
}

void MicClass::end(void)
{
    if (!active_) {
        return;
    }
    audio_adc_close();
    active_ = false;
}

void MicClass::flush(void)
{
    if (active_) {
        audio_adc_flush();
    }
}

size_t MicClass::available(void) const
{
    if (!active_) {
        return 0U;
    }
    return audio_adc_available();
}

size_t MicClass::read(int16_t *out, size_t max_samples, uint32_t timeout_ms)
{
    if (!active_ || out == nullptr || max_samples == 0U) {
        return 0U;
    }
    return audio_adc_read(out, max_samples, timeout_ms);
}

size_t MicClass::readWithRef(int16_t *mic_out, int16_t *ref_out,
                             size_t max_samples, uint32_t timeout_ms)
{
    if (!active_ || mic_out == nullptr || ref_out == nullptr || max_samples == 0U) {
        return 0U;
    }
    return audio_adc_read_aec(mic_out, ref_out, max_samples, timeout_ms);
}

size_t MicClass::record(int16_t *out, size_t total_samples, uint32_t chunk_timeout_ms)
{
    if (!active_ || out == nullptr || total_samples == 0U) {
        return 0U;
    }
    size_t got = 0U;
    int empty_reads = 0;
    while (got < total_samples && empty_reads < 10) {
        size_t req = total_samples - got;
        if (req > 160U) {
            req = 160U;
        }
        size_t n = audio_adc_read(out + got, req, chunk_timeout_ms);
        if (n == 0U) {
            empty_reads++;
        } else {
            empty_reads = 0;
            got += n;
        }
    }
    return got;
}

bool MicClass::hasRef(void) const
{
    return active_ && (audio_adc_is_aec_mode() != 0);
}

uint32_t MicClass::irqCount(void) const
{
    return audio_adc_get_irq_count();
}

uint32_t MicClass::sampleCount(void) const
{
    return audio_adc_get_sample_count();
}
