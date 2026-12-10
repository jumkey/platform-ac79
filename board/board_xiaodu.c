#include "board_xiaodu.h"
#include "wl82_regs.h"
#include "osal.h"
#include <stddef.h>

#define SAR_ADC_ENABLE          0x0010U
#define SAR_ADC_KICK            0x0040U
#define SAR_ADC_PENDING         0x0080U
#define SAR_ADC_TIMING_DEFAULT  0xf00eU

/* WL82 SAR ch2 is AD_CH_PA10 (external 1:2 battery voltage divider on PA10). */
#define SAR_CH_VBAT             2U
#define SAR_CH_ADKEY            3U

static uint8_t s_pa_mute_val = 0U;

void board_xiaodu_init(void)
{
    /* Hold PC0 high to keep battery power latched. */
    JL_PORTC->OUT |= 1U;
    JL_PORTC->DIR &= ~1U;
    JL_PORTC->DIE |= 1U;

    /* PB1 -> ADKey analog input (disable digital input buffer). */
    JL_PORTB->DIR |= (1U << 1);
    JL_PORTB->DIE &= ~(1U << 1);

    /* PA08 -> USB charger status digital input. */
    JL_PORTA->DIR |= (1U << 8);
    JL_PORTA->DIE |= (1U << 8);
    JL_PORTA->PU &= ~(1U << 8);
    JL_PORTA->PD &= ~(1U << 8);

    /* PA10 -> External 1:2 battery divider analog input (matches bb.bin 0x0201bea0..0x0201bec0). */
    JL_PORTA->DIR |= (1U << 10);
    JL_PORTA->DIE &= ~(1U << 10);
    JL_PORTA->PU &= ~(1U << 10);
    JL_PORTA->PD &= ~(1U << 10);

    /* PA4 -> PA_EN auto-polarity detection (matches bb.bin 0x0200a6ec..0x0200a720). */
    JL_PORTA->DIE |= (1U << 4);
    JL_PORTA->PU &= ~(1U << 4);
    JL_PORTA->PD &= ~(1U << 4);
    JL_PORTA->DIR |= (1U << 4);
    udelay(10000U);
    s_pa_mute_val = (uint8_t)((JL_PORTA->IN >> 4) & 1U);
    board_pa_mute(1);
}

uint16_t sar_adc_read(uint8_t ch)
{
    uint32_t ctrl = SAR_ADC_TIMING_DEFAULT | SAR_ADC_ENABLE |
                    (((uint32_t)ch & 0x0fU) << 8);

    JL_ADC->CON = ctrl | SAR_ADC_KICK;

    for (uint32_t i = 0; i < 200U; i++) {
        if (JL_ADC->CON & SAR_ADC_PENDING) {
            break;
        }
        udelay(5U);
    }

    uint16_t raw = (uint16_t)(JL_ADC->RES & 0x3ffU);
    JL_ADC->CON = ctrl & ~SAR_ADC_ENABLE;
    return raw;
}

uint32_t board_read_vbat_mv(uint16_t *out_raw)
{
    uint16_t raw = sar_adc_read(SAR_CH_VBAT);
    if (out_raw != NULL) {
        *out_raw = raw;
    }
    /* Scaled against WL82 1.6 V / VBAT divider (600 raw -> ~3902 mV). */
    return ((uint32_t)raw * 1600U + 123U) / 246U;
}

uint8_t board_vbat_percent(uint32_t mv)
{
    if (mv <= 3300U) {
        return 0U;
    }
    if (mv >= 4200U) {
        return 100U;
    }
    return (uint8_t)(((mv - 3300U) * 100U) / 900U);
}

int board_is_charging(void)
{
    return (int)((JL_PORTA->IN >> 8) & 1U);
}

int board_read_adkey(uint16_t *out_raw)
{
    uint16_t raw = sar_adc_read(SAR_CH_ADKEY);
    if (out_raw != NULL) {
        *out_raw = raw;
    }
    /* Physical 3-button Xiaodu PCB ADKey ranges (K11 ~65, K6+K9 ~192, K9 ~289, K6 ~429). */
    if (raw >= 852U) {
        return XIAODU_KEY_NONE;
    }
    if (raw < 130U) {
        return XIAODU_KEY_PWR;
    }
    if (raw < 240U) {
        return XIAODU_KEY_NET_COMBO;
    }
    if (raw < 360U) {
        return XIAODU_KEY_MODE;
    }
    if (raw < 600U) {
        return XIAODU_KEY_MIC;
    }
    return XIAODU_KEY_TEST;
}

const char *board_key_name(int key)
{
    switch (key) {
    case XIAODU_KEY_PWR:       return "PWR";
    case XIAODU_KEY_NET_COMBO: return "NET";
    case XIAODU_KEY_VOL_DN:    return "VOL-";
    case XIAODU_KEY_MODE:      return "MODE";
    case XIAODU_KEY_VOL_UP:    return "VOL+";
    case XIAODU_KEY_MIC:       return "MIC";
    case XIAODU_KEY_TEST:      return "TEST";
    default:                   return "NONE";
    }
}

static void gpio_set_output(JL_PORT_TypeDef *port, uint32_t mask, int level, int strong_drive)
{
    port->PU &= ~mask;
    port->PD &= ~mask;
    port->DIE |= mask;
    if (strong_drive) {
        port->HD |= mask;
    }
    if (level != 0) {
        port->OUT |= mask;
    } else {
        port->OUT &= ~mask;
    }
    port->DIR &= ~mask;
}

void board_pa_set_raw(int level)
{
    gpio_set_output(JL_PORTA, (1U << 4), level, 0);
}

void board_pa_mute(int mute)
{
    int level = mute ? (int)s_pa_mute_val : (int)(s_pa_mute_val ^ 1U);
    board_pa_set_raw(level);
}

int board_pa_mute_level(void)
{
    return (int)s_pa_mute_val;
}

void board_led_set_pin(uint8_t portc_bit, int level)
{
    if (portc_bit == 0U || portc_bit >= 16U) {
        return;
    }
    gpio_set_output(JL_PORTC, (1U << portc_bit), level, 1);
}

void board_led_set_pa1(int level)
{
    gpio_set_output(JL_PORTA, (1U << 1), level, 1);
}

static JL_PORT_TypeDef *resolve_safe_probe_port(char port_char, uint8_t bit)
{
    if (bit >= 16U) {
        return NULL;
    }
    switch (port_char) {
    case 'A':
        if (bit == 4U || bit == 8U || bit == 10U) {
            return NULL; /* PA4=PA_EN, PA8=chg, PA10=VBAT ADC */
        }
        return JL_PORTA;
    case 'B':
        if (bit == 1U || bit == 8U) {
            return NULL; /* PB1=ADKey/reset, PB8=shared pad with PC0 power-hold */
        }
        return JL_PORTB;
    case 'C':
        if (bit == 0U || bit == 5U) {
            return NULL; /* PC0=power-hold latch, PC5=shared pad with PC2 */
        }
        return JL_PORTC;
    case 'H':
        if (bit == 4U || bit == 6U || bit == 7U || bit == 8U || bit == 9U) {
            return NULL; /* PH4/PH6=AUX3/AEC, PH7/PH8/PH9=MIC1/shared pad */
        }
        return JL_PORTH;
    default:
        return NULL;
    }
}

void board_gpio_set_output(char port_char, uint8_t bit, int level)
{
    JL_PORT_TypeDef *port = resolve_safe_probe_port(port_char, bit);
    if (port == NULL) {
        return;
    }
    gpio_set_output(port, (1U << bit), level, 1);
}

void board_gpio_set_input_mode(char port_char, uint8_t bit, int pull)
{
    JL_PORT_TypeDef *port = resolve_safe_probe_port(port_char, bit);
    if (port == NULL) {
        return;
    }
    uint32_t mask = 1U << bit;
    port->DIR |= mask;
    port->DIE |= mask;
    port->HD &= ~mask;
    if (pull > 0) {
        port->PD &= ~mask;
        port->PU |= mask;
    } else if (pull < 0) {
        port->PU &= ~mask;
        port->PD |= mask;
    } else {
        port->PU &= ~mask;
        port->PD &= ~mask;
    }
}

void board_gpio_set_input(char port_char, uint8_t bit)
{
    board_gpio_set_input_mode(port_char, bit, 0);
}

int board_gpio_read(char port_char, uint8_t bit)
{
    JL_PORT_TypeDef *port = resolve_safe_probe_port(port_char, bit);
    if (port == NULL) {
        return -1;
    }
    return (int)((port->IN >> bit) & 1U);
}

int board_gpio_is_safe(char port_char, uint8_t bit)
{
    return (resolve_safe_probe_port(port_char, bit) != NULL) ? 1 : 0;
}
