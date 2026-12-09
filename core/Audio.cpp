#include "Audio.h"
#include "Arduino.h"
#include "audio_codec.h"
#include "board_xiaodu.h"

AudioClass Audio;

bool AudioClass::begin(uint32_t sample_rate, uint16_t volume)
{
    if (active_) {
        if (audio_dac_get_sample_rate() == sample_rate) {
            audio_dac_set_volume(volume);
            setMuted(false);
            return true;
        }
        end();
    }
    if (audio_dac_open(sample_rate, volume) != 0) {
        return false;
    }
    delay(30);
    board_pa_mute(0);
    delay(130);
    active_ = true;
    muted_ = false;
    return true;
}

void AudioClass::end(void)
{
    if (!active_) {
        return;
    }
    board_pa_mute(1);
    muted_ = true;
    delay(30);
    audio_dac_close();
    active_ = false;
}

void AudioClass::setMuted(bool muted)
{
    board_pa_mute(muted ? 1 : 0);
    if (!muted && muted_) {
        delay(130);
    }
    muted_ = muted;
}

void AudioClass::setPaRaw(int level)
{
    board_pa_set_raw(level);
}

void AudioClass::setVolume(uint16_t volume)
{
    audio_dac_set_volume(volume);
}

void AudioClass::flush(void)
{
    if (active_) {
        audio_dac_flush();
    }
}

void AudioClass::markEndOfStream(void)
{
    if (active_) {
        audio_dac_mark_eos();
    }
}

size_t AudioClass::write(const int16_t *pcm, size_t samples, uint32_t timeout_ms)
{
    if (!active_ || pcm == nullptr || samples == 0U) {
        return 0U;
    }
    return audio_dac_write(pcm, samples, timeout_ms);
}

bool AudioClass::playTone(uint32_t freq_hz, uint32_t duration_ms, int16_t amplitude)
{
    if (!active_) {
        return false;
    }
    return audio_dac_play_tone(freq_hz, duration_ms, amplitude) == 0;
}

uint32_t AudioClass::sampleRate(void) const
{
    return audio_dac_get_sample_rate();
}

uint32_t AudioClass::irqCount(void) const
{
    return audio_dac_get_irq_count();
}

size_t AudioClass::buffered(void) const
{
    return audio_dac_buffered();
}

uint32_t AudioClass::underrunCount(void) const
{
    return audio_dac_get_underrun_count();
}
