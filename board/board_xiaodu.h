#ifndef BOARD_XIAODU_H
#define BOARD_XIAODU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum xiaodu_key {
    XIAODU_KEY_NONE      = -1,
    XIAODU_KEY_PWR       = 0,  /* K11 (physical): raw ~0 */
    XIAODU_KEY_NET_COMBO = 1,  /* K6+K9 combo (physical): raw ~92..208 */
    XIAODU_KEY_VOL_DN    = 2,
    XIAODU_KEY_MODE      = 3,  /* K9 (physical): raw ~289 */
    XIAODU_KEY_VOL_UP    = 4,
    XIAODU_KEY_MIC       = 5,  /* K6 (physical): raw ~429 */
    XIAODU_KEY_TEST      = 6,
};

void board_xiaodu_init(void);

uint16_t sar_adc_read(uint8_t ch);
uint32_t board_read_vbat_mv(uint16_t *out_raw);
uint8_t board_vbat_percent(uint32_t mv);
int board_is_charging(void);
int board_read_adkey(uint16_t *out_raw);
const char *board_key_name(int key);

/*
 * Speaker amplifier enable/mute on PA4 with boot-time auto-polarity detection
 * matching stock bb.bin (0x0200a6ec -> 0x0201ce86).
 */
void board_pa_mute(int mute);
void board_pa_set_raw(int level);
int board_pa_mute_level(void);
void board_led_set_pin(uint8_t portc_bit, int level);
void board_led_set_pa1(int level);
void board_gpio_set_output(char port_char, uint8_t bit, int level);
void board_gpio_set_input(char port_char, uint8_t bit);
void board_gpio_set_input_mode(char port_char, uint8_t bit, int pull);
int board_gpio_read(char port_char, uint8_t bit);
int board_gpio_is_safe(char port_char, uint8_t bit);

#ifdef __cplusplus
}
#endif

#endif /* BOARD_XIAODU_H */
