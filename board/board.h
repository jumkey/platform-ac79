#ifndef AC79_BOARD_H
#define AC79_BOARD_H

#include "wl82_regs.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void board_init_memory(void);
void board_early_init(const struct boot_device_info *info);
const struct boot_device_info *board_get_boot_info(void);

void board_putc(char c);
void board_puts(const char *s);
void board_printf(const char *fmt, ...);

void board_reboot_to_bootloader(void);
void board_panic_loop(void) __attribute__((noreturn));
void board_enable_dcdc14(void);

void ac79_get_device_mac(uint8_t out_mac[6]);
const char *ac79_get_device_mac_source(void);

#ifdef __cplusplus
}
#endif

#endif /* AC79_BOARD_H */
