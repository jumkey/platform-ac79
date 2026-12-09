#ifndef AC79_USB_CDC_H
#define AC79_USB_CDC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void usb_cdc_init(void);
void usb_cdc_deinit(void);
void usb_cdc_poll(void);
void usb_cdc_putc(char c);
size_t usb_cdc_write(const void *buf, size_t len);
size_t usb_cdc_rx_available(void);
size_t usb_cdc_read(void *buf, size_t max_len);
int usb_cdc_is_connected(void);
int usb_cdc_is_enumerating(void);

#ifdef __cplusplus
}
#endif

#endif /* AC79_USB_CDC_H */
