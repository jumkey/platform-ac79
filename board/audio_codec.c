#include "audio_codec.h"
#include "wl82_regs.h"
#include "irq.h"
#include "FreeRTOS.h"
#include "semphr.h"
#include "osal.h"

#include <stddef.h>
#include <string.h>

_Static_assert(offsetof(JL_AUDIO_TypeDef, ADC_CON) == 0x40U,
               "JL_AUDIO ADC_CON offset mismatch");

#define AUDIO_CON_EN        0x0010U
#define AUDIO_CON_IE        0x0020U
#define AUDIO_CON_CPND      0x0040U
#define AUDIO_CON_PND       0x0080U
#define AUDIO_DAC_RUN_BITS  ((1U << 27) | (1U << 16) | (0x0eU << 12) | (1U << 8))

/* 960 samples = 40 ms @ 24 kHz / 60 ms @ 16 kHz in internal SRAM (3 x PNS). */
#define DAC_DMA_LEN         960U
#define DAC_DMA_PNS         320U
#define DAC_DMA_GUARD       320U
/* 16384 samples = 682 ms @ 24 kHz SPSC software ring buffer in SDRAM. */
#define DAC_FIFO_LEN        16384U
#define DAC_FIFO_MASK       (DAC_FIFO_LEN - 1U)

#define ADC_DMA_LEN         640U
#define ADC_DMA_PNS         160U
/* 8192 samples = 512 ms @ 16 kHz software ring buffer in SDRAM. */
#define ADC_FIFO_LEN        8192U
#define ADC_FIFO_MASK       (ADC_FIFO_LEN - 1U)

static int16_t s_dac_dma_buf[DAC_DMA_LEN] __attribute__((aligned(4)));
static int16_t s_dac_fifo[DAC_FIFO_LEN] __attribute__((section(".sdram_bss")));
static int16_t s_adc_dma_buf[ADC_DMA_LEN * 4U] __attribute__((aligned(4)));
static int16_t s_adc_fifo[ADC_FIFO_LEN] __attribute__((section(".sdram_bss")));
static int16_t s_ref_fifo[ADC_FIFO_LEN] __attribute__((section(".sdram_bss")));

static volatile uint32_t s_dac_fifo_head = 0U;
static volatile uint32_t s_dac_fifo_tail = 0U;
static volatile uint32_t s_adc_fifo_head = 0U;
static volatile uint32_t s_adc_fifo_tail = 0U;

static volatile uint32_t s_dac_irqs = 0U;
static volatile uint32_t s_dac_underruns = 0U;
static volatile uint32_t s_adc_irqs = 0U;
static volatile uint32_t s_adc_total_samples = 0U;
static volatile uint8_t s_dac_flushed = 0U;
static volatile uint8_t s_dac_flush_req = 0U;
static volatile uint8_t s_dac_stream_active = 0U;

static uint32_t s_dac_sr = 16000U;
static uint8_t s_dac_open = 0U;
static uint8_t s_adc_open = 0U;
static uint8_t s_adc_aec_mode = 0U;
static uint8_t s_irq_registered = 0U;
static uint8_t s_audio_ana_inited = 0U;

static StaticSemaphore_t s_dac_sem_buf;
static SemaphoreHandle_t s_dac_sem = NULL;
static StaticSemaphore_t s_adc_sem_buf;
static SemaphoreHandle_t s_adc_sem = NULL;

/* 64-entry Q15 full-period sine lookup table (peak 32767). */
static const int16_t s_sin64_q15[64] = {
        0,   3212,   6393,   9512,  12539,  15446,  18204,  20787,
    23170,  25329,  27245,  28898,  30273,  31356,  32137,  32609,
    32767,  32609,  32137,  31356,  30273,  28898,  27245,  25329,
    23170,  20787,  18204,  15446,  12539,   9512,   6393,   3212,
        0,  -3212,  -6393,  -9512, -12539, -15446, -18204, -20787,
   -23170, -25329, -27245, -28898, -30273, -31356, -32137, -32609,
   -32767, -32609, -32137, -31356, -30273, -28898, -27245, -25329,
   -23170, -20787, -18204, -15446, -12539,  -9512,  -6393,  -3212,
};

static int sr_to_code(uint32_t sr)
{
    switch (sr) {
    case 48000U: return 4;
    case 44100U: return 5;
    case 32000U: return 6;
    case 24000U: return 8;
    case 22050U: return 9;
    case 16000U: return 10;
    case 12000U: return 12;
    case 11025U: return 13;
    case 8000U:  return 14;
    default:     return -1;
    }
}

static void audio_irq_handler(void)
{
    BaseType_t woken = pdFALSE;

    if (JL_AUDIO->DAC_CON & AUDIO_CON_PND) {
        if (!s_dac_open) {
            JL_AUDIO->DAC_CON &= ~AUDIO_CON_IE;
            JL_AUDIO->DAC_CON |= AUDIO_CON_CPND;
            s_dac_irqs++;
        } else {
            s_dac_irqs++;
            if (s_dac_flush_req) {
                s_dac_fifo_tail = s_dac_fifo_head;
                memset(s_dac_dma_buf, 0, sizeof(s_dac_dma_buf));
                s_dac_flush_req = 0U;
                s_dac_stream_active = 0U;
            }
            uint16_t hrp = JL_AUDIO->DAC_HRP % DAC_DMA_LEN;
            uint16_t swp = JL_AUDIO->DAC_SWP % DAC_DMA_LEN;
            uint16_t queued = (swp >= hrp) ? (uint16_t)(swp - hrp)
                                           : (uint16_t)(DAC_DMA_LEN - hrp + swp);
            uint16_t target = DAC_DMA_LEN - DAC_DMA_GUARD;
            uint16_t need = (queued < target) ? (uint16_t)(target - queued) : 0U;
            if (need > 0U) {
                uint32_t head = s_dac_fifo_head;
                uint32_t tail = s_dac_fifo_tail;
                uint16_t pos = swp;
                for (uint16_t i = 0U; i < need; i++) {
                    int16_t sample = 0;
                    if (tail != head) {
                        sample = s_dac_fifo[tail];
                        tail = (tail + 1U) & DAC_FIFO_MASK;
                    } else if (s_dac_stream_active) {
                        s_dac_underruns++;
                        s_dac_stream_active = 0U;
                    }
                    s_dac_dma_buf[pos] = sample;
                    pos++;
                    if (pos >= DAC_DMA_LEN) {
                        pos = 0U;
                    }
                }
                __asm__ volatile ("csync" ::: "memory");
                s_dac_fifo_tail = tail;
                JL_AUDIO->DAC_SWN = need;
            }
            JL_AUDIO->DAC_CON |= AUDIO_CON_CPND;
            if (s_dac_sem != NULL) {
                (void)xSemaphoreGiveFromISR(s_dac_sem, &woken);
            }
        }
    }

    if (JL_AUDIO->ADC_CON & AUDIO_CON_PND) {
        if (!s_adc_open) {
            JL_AUDIO->ADC_CON &= ~AUDIO_CON_IE;
            JL_AUDIO->ADC_CON |= AUDIO_CON_CPND;
            s_adc_irqs++;
            portYIELD_FROM_ISR(woken);
            return;
        }
        uint16_t srp = (uint16_t)(JL_AUDIO->ADC_SRP % ADC_DMA_LEN);
        uint16_t srn = JL_AUDIO->ADC_PNS;
        if (srn == 0U || srn > ADC_DMA_LEN) {
            srn = ADC_DMA_PNS;
        }
        s_adc_irqs++;

        uint32_t head = s_adc_fifo_head;
        uint32_t tail = s_adc_fifo_tail;
        if (s_adc_aec_mode) {
            /* WL82 multi-channel ADC runs with all 4 slots enabled (all_channel_open=1):
             * slot 0 = Ch0, slot 1 = Ch1 (MIC1), slot 2 = Ch2, slot 3 = Ch3 (AUX3). */
            for (uint16_t i = 0U; i < srn; i++) {
                uint16_t idx = (uint16_t)((srp + i) % ADC_DMA_LEN);
                uint32_t next = (head + 1U) & ADC_FIFO_MASK;
                if (next != tail) {
                    s_adc_fifo[head] = s_adc_dma_buf[(size_t)idx * 4U + 1U];
                    s_ref_fifo[head] = s_adc_dma_buf[(size_t)idx * 4U + 3U];
                    head = next;
                } else {
                    /* FIFO full: drop incoming pair to preserve strict SPSC ownership of tail. */
                    break;
                }
            }
        } else {
            for (uint16_t i = 0U; i < srn; i++) {
                uint16_t idx = (uint16_t)((srp + i) % ADC_DMA_LEN);
                uint32_t next = (head + 1U) & ADC_FIFO_MASK;
                if (next != tail) {
                    s_adc_fifo[head] = s_adc_dma_buf[idx];
                    head = next;
                } else {
                    /* FIFO full: drop incoming sample to preserve strict SPSC ownership of tail. */
                    break;
                }
            }
        }
        __asm__ volatile ("csync" ::: "memory");
        s_adc_fifo_head = head;
        s_adc_total_samples += srn;
        JL_AUDIO->ADC_SRN = srn;
        JL_AUDIO->ADC_CON |= AUDIO_CON_CPND;
        if (s_adc_sem != NULL) {
            (void)xSemaphoreGiveFromISR(s_adc_sem, &woken);
        }
    }

    portYIELD_FROM_ISR(woken);
}

static void audio_analog_init_once(void)
{
    if (s_audio_ana_inited) {
        return;
    }
    JL_ANA_AUDIO->DAA_CON0 = 0x8c4153fbU; /* Audio LDO, VCM, VBG, bias, DAC_L analog en (bit 16) */
    uint32_t g5 = 8U; /* Clean -8 dB analog PGA headroom paired with optimal digital gain */
    JL_ANA_AUDIO->DAA_CON1 = (g5 << 15) | (g5 << 10) | (g5 << 5) | g5;
    JL_ANA_AUDIO->DAA_CON2 = 0x00000001U; /* DAC_L output enable, unmuted */
    JL_ANA_AUDIO->DAA_CON3 = 0x00000004U;
    __asm__ volatile ("csync" ::: "memory");
    msleep(200U); /* VCM capacitor settle */
    s_audio_ana_inited = 1U;
}

static void ensure_audio_irq_registered(void)
{
    if (!s_irq_registered) {
        request_irq(IRQ_AUDIO_IDX, 2U, audio_irq_handler, 0U);
        s_irq_registered = 1U;
    }
}

int audio_dac_open(uint32_t sample_rate, uint16_t volume)
{
    int sr_code = sr_to_code(sample_rate);
    if (sr_code < 0) {
        return -1;
    }

    audio_analog_init_once();

    if (s_dac_sem == NULL) {
        s_dac_sem = xSemaphoreCreateBinaryStatic(&s_dac_sem_buf);
    }
    if (s_dac_sem != NULL) {
        (void)xSemaphoreTake(s_dac_sem, 0);
    }

    JL_AUDIO->DAC_CON = AUDIO_CON_CPND;
    memset(s_dac_dma_buf, 0, sizeof(s_dac_dma_buf));
    s_dac_fifo_head = 0U;
    s_dac_fifo_tail = 0U;

    s_dac_sr = sample_rate;
    s_dac_irqs = 0U;
    s_dac_underruns = 0U;
    s_dac_flushed = 0U;
    s_dac_flush_req = 0U;
    s_dac_stream_active = 0U;
    s_dac_open = 1U;

    ensure_audio_irq_registered();

    JL_ANA_AUDIO->DAA_CON0 = (JL_ANA_AUDIO->DAA_CON0 & ~0x000f0000U) | (1U << 16);
    JL_ANA_AUDIO->DAA_CON2 = (JL_ANA_AUDIO->DAA_CON2 | 0x00000001U) & ~0x00000040U;

    JL_CLK_CON1 &= ~(3U << 2); /* DAC_CLOCK_IN_PLL24M */
    JL_AUDIO->DAC_ADR = (uint32_t)(uintptr_t)s_dac_dma_buf;
    JL_AUDIO->DAC_LEN = DAC_DMA_LEN;
    JL_AUDIO->DAC_PNS = DAC_DMA_PNS;
    JL_AUDIO->DAC_HRP = 0U;
    JL_AUDIO->DAC_SWP = 0U;
    JL_AUDIO->DAC_DTV = 0U;
    JL_AUDIO->DAC_DTB = 0U;
    JL_AUDIO->DAC_TM0 = 0U;
    JL_AUDIO->DAC_TM1 = 0U;
    audio_dac_set_volume(volume);
    __asm__ volatile ("csync" ::: "memory");
    JL_AUDIO->DAC_CON = AUDIO_DAC_RUN_BITS | (uint32_t)sr_code | AUDIO_CON_EN | AUDIO_CON_CPND;
    JL_AUDIO->DAC_SWN = (uint16_t)(DAC_DMA_LEN - DAC_DMA_GUARD);
    JL_AUDIO->DAC_CON |= AUDIO_CON_IE;
    return 0;
}

void audio_dac_set_volume(uint16_t volume)
{
    uint32_t dig = 0U;
    uint32_t g5 = 0U;
    if (volume > 0U) {
        if (volume > 16384U) {
            volume = 16384U;
        }
        if (volume <= 4096U) {
            g5 = 4U;
            dig = 7400U + ((uint32_t)volume * 7400U) / 4096U;
        } else if (volume <= 8192U) {
            g5 = 4U + (((uint32_t)(volume - 4096U) * 4U) / 4096U); /* 4..8 */
            dig = 14800U + (((uint32_t)(volume - 4096U) * 680U) / 4096U);
        } else if (volume <= 12288U) {
            g5 = 8U + (((uint32_t)(volume - 8192U) * 3U) / 4096U); /* 8..11 */
            dig = 15480U + (((uint32_t)(volume - 8192U) * 220U) / 4096U);
        } else {
            g5 = 11U + (((uint32_t)(volume - 12288U) * 3U) / 4096U); /* 11..14 */
            dig = 15700U + (((uint32_t)(volume - 12288U) * 170U) / 4096U);
        }
    }
    if (s_audio_ana_inited) {
        JL_ANA_AUDIO->DAA_CON1 = (JL_ANA_AUDIO->DAA_CON1 & 0xFFF00000U) |
                                 (g5 << 15) | (g5 << 10) | (g5 << 5) | g5;
    }
    if (s_dac_open) {
        uint32_t vl = (dig << 16) | dig;
        JL_AUDIO->DAC_VL0 = vl;
        JL_AUDIO->DAC_VL1 = vl;
    }
}

void audio_dac_flush(void)
{
    if (!s_dac_open) {
        return;
    }
    s_dac_flushed = 1U;
    s_dac_flush_req = 1U;
    s_dac_stream_active = 0U;
    memset(s_dac_dma_buf, 0, sizeof(s_dac_dma_buf));
    __asm__ volatile ("csync" ::: "memory");
    if (s_dac_sem != NULL) {
        (void)xSemaphoreGive(s_dac_sem);
    }
}

void audio_dac_mark_eos(void)
{
    s_dac_stream_active = 0U;
}

size_t audio_dac_write(const int16_t *pcm, size_t samples, uint32_t timeout_ms)
{
    if (!s_dac_open || pcm == NULL || samples == 0U) {
        return 0U;
    }

    s_dac_flushed = 0U;
    for (int w = 0; w < 15 && s_dac_flush_req; w++) {
        msleep(1U);
    }
    if (s_dac_flush_req) {
        s_dac_fifo_tail = s_dac_fifo_head;
        s_dac_flush_req = 0U;
    }

    size_t written = 0U;
    u32 start_ms = sys_timer_get_ms();

    while (written < samples) {
        if (!s_dac_open || s_dac_flushed) {
            break;
        }
        uint32_t head = s_dac_fifo_head;
        uint32_t tail = s_dac_fifo_tail;
        uint32_t used = (head - tail) & DAC_FIFO_MASK;
        uint32_t free_slots = (DAC_FIFO_LEN - 1U) - used;
        if (free_slots == 0U) {
            u32 elapsed = sys_timer_get_ms() - start_ms;
            if (elapsed >= timeout_ms) {
                break;
            }
            int wait_ticks = (int)pdMS_TO_TICKS(timeout_ms - elapsed);
            if (wait_ticks <= 0) {
                wait_ticks = 1;
            }
            if (s_dac_sem != NULL) {
                (void)xSemaphoreTake(s_dac_sem, 0);
            }
            if (((s_dac_fifo_head - s_dac_fifo_tail) & DAC_FIFO_MASK) < (DAC_FIFO_LEN - 1U)) {
                continue;
            }
            if (s_dac_sem != NULL) {
                (void)xSemaphoreTake(s_dac_sem, (TickType_t)wait_ticks);
            }
            continue;
        }

        size_t remain = samples - written;
        size_t chunk = (remain < (size_t)free_slots) ? remain : (size_t)free_slots;
        for (size_t i = 0U; i < chunk; i++) {
            s_dac_fifo[head] = pcm[written + i];
            head = (head + 1U) & DAC_FIFO_MASK;
        }
        __asm__ volatile ("csync" ::: "memory");
        s_dac_fifo_head = head;
        s_dac_stream_active = 1U;
        written += chunk;
    }

    return written;
}

int audio_dac_play_tone(uint32_t freq_hz, uint32_t duration_ms, int16_t amplitude)
{
    if (!s_dac_open || freq_hz == 0U || duration_ms == 0U) {
        return -1;
    }

    int16_t chunk[160];
    size_t total_samples = ((size_t)s_dac_sr * duration_ms) / 1000U;
    uint32_t phase = 0U;
    uint32_t phase_inc = (uint32_t)((((uint64_t)freq_hz) << 32) / s_dac_sr);
    size_t sent = 0U;

    while (sent < total_samples) {
        size_t n = total_samples - sent;
        if (n > 160U) {
            n = 160U;
        }
        for (size_t i = 0U; i < n; i++) {
            uint32_t idx0 = (phase >> 26) & 63U;
            uint32_t idx1 = (idx0 + 1U) & 63U;
            uint32_t frac = (phase >> 18) & 0xffU;
            int32_t s0 = s_sin64_q15[idx0];
            int32_t s1 = s_sin64_q15[idx1];
            int32_t interp = s0 + (((s1 - s0) * (int32_t)frac) >> 8);
            chunk[i] = (int16_t)((interp * (int32_t)amplitude) >> 15);
            phase += phase_inc;
        }
        if (audio_dac_write(chunk, n, 1000U) != n) {
            return -1;
        }
        sent += n;
    }

    memset(chunk, 0, sizeof(chunk));
    size_t pad = ((size_t)s_dac_sr * 30U) / 1000U;
    while (pad > 0U) {
        size_t n = (pad > 160U) ? 160U : pad;
        if (audio_dac_write(chunk, n, 1000U) != n) {
            break;
        }
        pad -= n;
    }

    audio_dac_mark_eos();
    u32 wait_start = sys_timer_get_ms();
    u32 wait_limit = duration_ms + 400U;
    while (audio_dac_buffered() > 0U && (sys_timer_get_ms() - wait_start) < wait_limit) {
        msleep(10U);
    }
    msleep(45U);

    return 0;
}

void audio_dac_close(void)
{
    if (!s_dac_open) {
        return;
    }
    if (!s_dac_flushed) {
        audio_dac_mark_eos();
        u32 wait_start = sys_timer_get_ms();
        while (audio_dac_buffered() > 0U && (sys_timer_get_ms() - wait_start) < 300U) {
            msleep(10U);
        }
        msleep(45U);
    }
    s_dac_open = 0U;
    JL_AUDIO->DAC_CON &= ~(AUDIO_CON_EN | AUDIO_CON_IE | (1U << 8));
    JL_AUDIO->DAC_CON |= AUDIO_CON_CPND;
    JL_AUDIO->DAC_ADR = 0U;
}

int audio_dac_is_open(void)
{
    return (int)s_dac_open;
}

uint32_t audio_dac_get_sample_rate(void)
{
    return s_dac_sr;
}

uint32_t audio_dac_get_irq_count(void)
{
    return s_dac_irqs;
}

size_t audio_dac_buffered(void)
{
    if (!s_dac_open) {
        return 0U;
    }
    uint32_t head = s_dac_fifo_head;
    uint32_t tail = s_dac_fifo_tail;
    return (size_t)((head - tail) & DAC_FIFO_MASK);
}

uint32_t audio_dac_get_underrun_count(void)
{
    return s_dac_underruns;
}

static int audio_adc_open_internal(uint32_t sample_rate, uint8_t aec_mode)
{
    int sr_code = sr_to_code(sample_rate);
    if (sr_code < 0) {
        return -1;
    }

    audio_analog_init_once();

    if (s_adc_sem == NULL) {
        s_adc_sem = xSemaphoreCreateBinaryStatic(&s_adc_sem_buf);
    }
    if (s_adc_sem != NULL) {
        (void)xSemaphoreTake(s_adc_sem, 0);
    }

    JL_AUDIO->ADC_CON = AUDIO_CON_CPND;
    memset(s_adc_dma_buf, 0, sizeof(s_adc_dma_buf));
    s_adc_fifo_head = 0U;
    s_adc_fifo_tail = 0U;
    s_adc_irqs = 0U;
    s_adc_total_samples = 0U;
    s_adc_aec_mode = aec_mode ? 1U : 0U;
    s_adc_open = 1U;

    ensure_audio_irq_registered();

    /* PH8/PH9 -> MIC1_P_N differential analog mic inputs; keep PH7 (bonded to PH8) Hi-Z. */
    uint32_t ph_mask = (1U << 7) | (1U << 8) | (1U << 9);
    if (s_adc_aec_mode) {
        /* PH4 -> AUX3 single-ended hardware AEC loopback input. */
        ph_mask |= (1U << 4);
    }
    JL_PORTH->DIR |= ph_mask;
    JL_PORTH->DIE &= ~ph_mask;
    JL_PORTH->PU  &= ~ph_mask;
    JL_PORTH->PD  &= ~ph_mask;

    /* Configure WL82 ADC analog registers for MIC1_P_N (Ch1: isel=2, gain=0x10, ldo=2). */
    JL_ANA_AUDIO->ADA_CON0 = (JL_ANA_AUDIO->ADA_CON0 & ~0xff0c0000U) |
                             0x10000000U | (2U << 18);
    JL_ANA_AUDIO->ADA_CON1 = (JL_ANA_AUDIO->ADA_CON1 & ~0x0000fe00U) |
                             0x00000001U | (2U << 14) | (1U << 13) | (1U << 11);
    if (JL_CHIP_ID == 0x6f01U) {
        JL_ANA_AUDIO->ADA_CON1 = (JL_ANA_AUDIO->ADA_CON1 | (1U << 24)) & ~(1U << 8);
    }
    audio_adc_set_analog(0U, 0x10U, 2U);
    if (s_adc_aec_mode) {
        /* Power on Ch3 ADC modulator & route AUX3 (LINEIN3 / PH4) to Ch3 (gain=10/15). */
        JL_ANA_AUDIO->ADA_CON0 = (JL_ANA_AUDIO->ADA_CON0 & ~((3U << 22) | (0x0fU << 12))) |
                                 (2U << 22) | (10U << 12);
        JL_ANA_AUDIO->ADA_CON2 &= ~((1U << 3) | (1U << 10) | (1U << 11));
        JL_ANA_AUDIO->DAA_CON1 |= (1U << 31) | (1U << 30);
        JL_ANA_AUDIO->DAA_CON3 |= (1U << 25);
        JL_ANA_AUDIO->ADA_CON1 = (JL_ANA_AUDIO->ADA_CON1 & ~0xfe000000U) |
                                 (2U << 30) | (1U << 29) | (1U << 27);
        JL_ANA_AUDIO->DAA_CON2 &= ~(1U << 23);
    } else {
        JL_ANA_AUDIO->ADA_CON1 &= ~((1U << 29) | (1U << 27));
        JL_ANA_AUDIO->DAA_CON1 &= ~((1U << 31) | (1U << 30));
        JL_ANA_AUDIO->DAA_CON3 &= ~(1U << 25);
    }
    JL_ANA_AUDIO->DAA_CON2 &= ~(1U << 21);
    __asm__ volatile ("csync" ::: "memory");

    JL_CLK_CON1 &= ~(3U << 2); /* DAC_CLOCK_IN_PLL24M */
    JL_AUDIO->ADC_CON = 0U;
    JL_AUDIO->ADC_ADR = (uint32_t)(uintptr_t)s_adc_dma_buf;
    JL_AUDIO->ADC_LEN = ADC_DMA_LEN;
    JL_AUDIO->ADC_PNS = ADC_DMA_PNS;
    JL_AUDIO->ADC_HWP = 0U;
    JL_AUDIO->ADC_SRP = 0U;
    /* WL82 multi-channel ADC requires all 4 channel bits (0x000f0000, all_channel_open=1)
     * rather than non-contiguous Ch1+Ch3 (0x000a0000), which stalls hardware DMA at HWP=0. */
    uint32_t ch_bits = s_adc_aec_mode ? 0x000f0000U : (1U << 17);
    __asm__ volatile ("csync" ::: "memory");
    JL_AUDIO->ADC_CON = AUDIO_CON_CPND;
    JL_AUDIO->ADC_CON |= (1U << 11);
    JL_AUDIO->ADC_CON |= (0x0eU << 12);
    JL_AUDIO->ADC_CON |= (uint32_t)sr_code;
    JL_AUDIO->ADC_CON |= ch_bits;
    JL_AUDIO->ADC_CON |= AUDIO_CON_CPND;
    JL_AUDIO->ADC_CON |= AUDIO_CON_IE;
    JL_AUDIO->ADC_CON |= AUDIO_CON_EN;
    JL_AUDIO->ADC_CON |= (1U << 8);
    msleep(120U);
    audio_adc_flush();
    return 0;
}

int audio_adc_open(uint32_t sample_rate)
{
    return audio_adc_open_internal(sample_rate, 0U);
}

int audio_adc_open_aec(uint32_t sample_rate)
{
    return audio_adc_open_internal(sample_rate, 1U);
}

size_t audio_adc_available(void)
{
    if (!s_adc_open) {
        return 0U;
    }
    uint32_t head = s_adc_fifo_head;
    uint32_t tail = s_adc_fifo_tail;
    return (size_t)((head - tail) & ADC_FIFO_MASK);
}

void audio_adc_flush(void)
{
    if (!s_adc_open) {
        return;
    }
    s_adc_fifo_tail = s_adc_fifo_head;
    if (s_adc_sem != NULL) {
        (void)xSemaphoreTake(s_adc_sem, 0);
    }
}

size_t audio_adc_read_aec(int16_t *mic_out, int16_t *ref_out, size_t max_samples, uint32_t timeout_ms)
{
    if (!s_adc_open || (mic_out == NULL && ref_out == NULL) || max_samples == 0U) {
        return 0U;
    }

    size_t got = 0U;
    u32 start_ms = sys_timer_get_ms();

    while (got < max_samples) {
        if (!s_adc_open) {
            break;
        }
        uint32_t head = s_adc_fifo_head;
        uint32_t tail = s_adc_fifo_tail;
        if (head == tail) {
            u32 elapsed = sys_timer_get_ms() - start_ms;
            if (elapsed >= timeout_ms) {
                break;
            }
            int wait_ticks = (int)pdMS_TO_TICKS(timeout_ms - elapsed);
            if (wait_ticks <= 0) {
                wait_ticks = 1;
            }
            if (s_adc_sem != NULL) {
                (void)xSemaphoreTake(s_adc_sem, 0);
            }
            if (s_adc_fifo_head != s_adc_fifo_tail) {
                continue;
            }
            JL_AUDIO->ADC_CON |= AUDIO_CON_IE;
            if (s_adc_sem != NULL) {
                (void)xSemaphoreTake(s_adc_sem, (TickType_t)wait_ticks);
            }
            continue;
        }

        while (tail != head && got < max_samples) {
            if (mic_out != NULL) {
                mic_out[got] = s_adc_fifo[tail];
            }
            if (ref_out != NULL) {
                ref_out[got] = s_adc_aec_mode ? s_ref_fifo[tail] : 0;
            }
            got++;
            tail = (tail + 1U) & ADC_FIFO_MASK;
        }
        __asm__ volatile ("csync" ::: "memory");
        s_adc_fifo_tail = tail;
    }

    return got;
}

size_t audio_adc_read(int16_t *out, size_t max_samples, uint32_t timeout_ms)
{
    return audio_adc_read_aec(out, NULL, max_samples, timeout_ms);
}

void audio_adc_close(void)
{
    if (!s_adc_open) {
        return;
    }
    s_adc_open = 0U;
    s_adc_aec_mode = 0U;
    JL_AUDIO->ADC_CON &= ~(AUDIO_CON_EN | AUDIO_CON_IE | (1U << 8) | 0x000f0000U);
    JL_AUDIO->ADC_CON |= AUDIO_CON_CPND;
    JL_AUDIO->ADC_ADR = 0U;
    JL_ANA_AUDIO->ADA_CON1 &= ~((1U << 0) | (1U << 11) | (1U << 13) | (1U << 27) | (1U << 29));
    JL_ANA_AUDIO->ADA_CON2 &= ~((1U << 1) | (1U << 3) | (1U << 6) | (1U << 7) | (1U << 15));
    JL_ANA_AUDIO->DAA_CON1 &= ~((1U << 30) | (1U << 31));
    JL_ANA_AUDIO->DAA_CON3 &= ~((1U << 10) | (1U << 25)); /* disable MIC_LDO & AUX3 path */
    __asm__ volatile ("csync" ::: "memory");
}

int audio_adc_is_open(void)
{
    return (int)s_adc_open;
}

int audio_adc_is_aec_mode(void)
{
    return (int)(s_adc_open && s_adc_aec_mode);
}

uint32_t audio_adc_get_irq_count(void)
{
    return s_adc_irqs;
}

uint32_t audio_adc_get_sample_count(void)
{
    return s_adc_total_samples;
}

void audio_adc_set_analog(uint8_t ch_mode, uint8_t gain, uint8_t ldo_vol)
{
    if (gain > 31U) {
        gain = 31U;
    }
    ldo_vol &= 3U;

    uint32_t ada2_ch = (1U << 7) | (1U << 6);
    uint32_t daa3_sh = 0U;
    if (ch_mode == 1U) {
        ada2_ch = (1U << 6);
        daa3_sh = (1U << 20); /* short unused MIC1_N */
    } else if (ch_mode == 2U) {
        ada2_ch = (1U << 7);
        daa3_sh = (1U << 21); /* short unused MIC1_P */
    }

    JL_ANA_AUDIO->DAA_CON3 = (JL_ANA_AUDIO->DAA_CON3 & ~0x003018c0U) |
                             daa3_sh | ((uint32_t)ldo_vol << 11) | (1U << 10);
    JL_ANA_AUDIO->ADA_CON2 = (JL_ANA_AUDIO->ADA_CON2 & ~((1U << 7) | (1U << 6) | 0x003e0000U)) |
                             (1U << 1) | ada2_ch | ((uint32_t)gain << 17);
    __asm__ volatile ("csync" ::: "memory");
}

void audio_adc_get_analog(uint32_t *daa3, uint32_t *ada1, uint32_t *ada2)
{
    if (daa3 != NULL) {
        *daa3 = JL_ANA_AUDIO->DAA_CON3;
    }
    if (ada1 != NULL) {
        *ada1 = JL_ANA_AUDIO->ADA_CON1;
    }
    if (ada2 != NULL) {
        *ada2 = JL_ANA_AUDIO->ADA_CON2;
    }
}

void audio_get_diag(struct audio_diag_info *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->dac_con = JL_AUDIO->DAC_CON;
    out->dac_vl0 = JL_AUDIO->DAC_VL0;
    out->dac_hrp = JL_AUDIO->DAC_HRP;
    out->dac_swp = JL_AUDIO->DAC_SWP;
    out->dac_irqs = s_dac_irqs;
    out->dac_underruns = s_dac_underruns;
    out->dac_buf = (uint32_t)audio_dac_buffered();
    out->adc_con = JL_AUDIO->ADC_CON;
    out->adc_hwp = JL_AUDIO->ADC_HWP;
    out->adc_srp = JL_AUDIO->ADC_SRP;
    out->adc_irqs = s_adc_irqs;
    out->adc_samples = s_adc_total_samples;
    out->daa_con0 = JL_ANA_AUDIO->DAA_CON0;
    out->daa_con1 = JL_ANA_AUDIO->DAA_CON1;
    out->daa_con2 = JL_ANA_AUDIO->DAA_CON2;
    out->daa_con3 = JL_ANA_AUDIO->DAA_CON3;
    out->ada_con0 = JL_ANA_AUDIO->ADA_CON0;
    out->ada_con1 = JL_ANA_AUDIO->ADA_CON1;
    out->ada_con2 = JL_ANA_AUDIO->ADA_CON2;
    out->pa4_out = (uint8_t)((JL_PORTA->OUT >> 4) & 1U);
    out->pa4_dir = (uint8_t)((JL_PORTA->DIR >> 4) & 1U);
    out->pa4_in = (uint8_t)((JL_PORTA->IN >> 4) & 1U);

    for (size_t i = 0U; i < 16U; i++) {
        out->adc_raw[i] = s_adc_dma_buf[i];
    }

    int64_t even_sum = 0;
    int64_t odd_sum = 0;
    size_t n_frames = ADC_DMA_LEN;
    size_t stride = s_adc_aec_mode ? 4U : 2U;
    size_t off0 = s_adc_aec_mode ? 1U : 0U;
    size_t off1 = s_adc_aec_mode ? 3U : 1U;
    for (size_t i = 0U; i < n_frames; i++) {
        even_sum += s_adc_dma_buf[i * stride + off0];
        odd_sum += s_adc_dma_buf[i * stride + off1];
    }
    int32_t even_dc = (int32_t)(even_sum / (int64_t)n_frames);
    int32_t odd_dc = (int32_t)(odd_sum / (int64_t)n_frames);
    out->even_dc = even_dc;
    out->odd_dc = odd_dc;

    int32_t even_pk = 0;
    int32_t odd_pk = 0;
    for (size_t i = 0U; i < n_frames; i++) {
        int32_t d0 = (int32_t)s_adc_dma_buf[i * stride + off0] - even_dc;
        if (d0 < 0) d0 = -d0;
        if (d0 > even_pk) even_pk = d0;

        int32_t d1 = (int32_t)s_adc_dma_buf[i * stride + off1] - odd_dc;
        if (d1 < 0) d1 = -d1;
        if (d1 > odd_pk) odd_pk = d1;
    }
    out->even_peak = even_pk;
    out->odd_peak = odd_pk;
}
