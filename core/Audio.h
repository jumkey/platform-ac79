#ifndef AC79_CORE_AUDIO_H
#define AC79_CORE_AUDIO_H

#include <stddef.h>
#include <stdint.h>

/**
 * Speaker playback API wrapping WL82 mono DAC + PA4 amplifier enable control.
 */
class AudioClass {
public:
    bool begin(uint32_t sample_rate = 16000U, uint16_t volume = 16384U);
    void end(void);

    void setMuted(bool muted);
    void setPaRaw(int level);
    void setVolume(uint16_t volume);
    void flush(void);
    void markEndOfStream(void);
    size_t write(const int16_t *pcm, size_t samples, uint32_t timeout_ms = 1000U);
    bool playTone(uint32_t freq_hz, uint32_t duration_ms, int16_t amplitude = 16000);
    bool isActive(void) const { return active_; }
    uint32_t sampleRate(void) const;
    uint32_t irqCount(void) const;
    size_t buffered(void) const;
    uint32_t underrunCount(void) const;

private:
    bool active_ = false;
    bool muted_ = true;
};

extern AudioClass Audio;

#endif /* AC79_CORE_AUDIO_H */
