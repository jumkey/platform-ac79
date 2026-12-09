#ifndef AUDIO_CODEC_H
#define AUDIO_CODEC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int audio_dac_open(uint32_t sample_rate, uint16_t volume);
size_t audio_dac_write(const int16_t *pcm, size_t samples, uint32_t timeout_ms);
int audio_dac_play_tone(uint32_t freq_hz, uint32_t duration_ms, int16_t amplitude);
void audio_dac_set_volume(uint16_t volume);
void audio_dac_flush(void);
void audio_dac_mark_eos(void);
void audio_dac_close(void);
int audio_dac_is_open(void);
uint32_t audio_dac_get_sample_rate(void);
uint32_t audio_dac_get_irq_count(void);
size_t audio_dac_buffered(void);
uint32_t audio_dac_get_underrun_count(void);

int audio_adc_open(uint32_t sample_rate);
int audio_adc_open_aec(uint32_t sample_rate);
size_t audio_adc_read(int16_t *out, size_t max_samples, uint32_t timeout_ms);
size_t audio_adc_read_aec(int16_t *mic_out, int16_t *ref_out, size_t max_samples, uint32_t timeout_ms);
size_t audio_adc_available(void);
void audio_adc_flush(void);
void audio_adc_close(void);
int audio_adc_is_open(void);
int audio_adc_is_aec_mode(void);
uint32_t audio_adc_get_irq_count(void);
uint32_t audio_adc_get_sample_count(void);
void audio_adc_set_analog(uint8_t ch_mode, uint8_t gain, uint8_t ldo_vol);
void audio_adc_get_analog(uint32_t *daa3, uint32_t *ada1, uint32_t *ada2);

struct audio_diag_info {
    uint32_t dac_con;
    uint32_t dac_vl0;
    uint32_t dac_hrp;
    uint32_t dac_swp;
    uint32_t dac_irqs;
    uint32_t dac_underruns;
    uint32_t dac_buf;
    uint32_t adc_con;
    uint32_t adc_hwp;
    uint32_t adc_srp;
    uint32_t adc_irqs;
    uint32_t adc_samples;
    uint32_t daa_con0;
    uint32_t daa_con1;
    uint32_t daa_con2;
    uint32_t daa_con3;
    uint32_t ada_con0;
    uint32_t ada_con1;
    uint32_t ada_con2;
    uint8_t  pa4_out;
    uint8_t  pa4_dir;
    uint8_t  pa4_in;
    int16_t adc_raw[16];
    int32_t even_dc;
    int32_t odd_dc;
    int32_t even_peak;
    int32_t odd_peak;
};

void audio_get_diag(struct audio_diag_info *out);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_CODEC_H */
