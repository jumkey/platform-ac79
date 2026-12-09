#ifndef AC79_CORE_MIC_H
#define AC79_CORE_MIC_H

#include <stddef.h>
#include <stdint.h>

/**
 * Microphone capture API wrapping WL82 MIC1_P_N (PH8/PH9) DMA ADC
 * and optional synchronized AUX3 (PH4) hardware loopback reference for AEC.
 */
class MicClass {
public:
    bool begin(uint32_t sample_rate = 16000U);
    bool beginWithRef(uint32_t sample_rate = 16000U);
    void end(void);

    void flush(void);
    size_t available(void) const;
    size_t read(int16_t *out, size_t max_samples, uint32_t timeout_ms = 100U);
    size_t readWithRef(int16_t *mic_out, int16_t *ref_out,
                       size_t max_samples, uint32_t timeout_ms = 100U);
    size_t record(int16_t *out, size_t total_samples, uint32_t chunk_timeout_ms = 100U);
    bool isActive(void) const { return active_; }
    bool hasRef(void) const;
    uint32_t irqCount(void) const;
    uint32_t sampleCount(void) const;

private:
    bool active_ = false;
};

extern MicClass Mic;

#endif /* AC79_CORE_MIC_H */
