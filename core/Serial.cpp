#include "Serial.h"
#include "Arduino.h"
#include "board.h"
#include "usb_cdc.h"

HardwareSerial Serial;

void HardwareSerial::begin(uint32_t baud)
{
    (void)baud;
}

void HardwareSerial::end(void)
{
    peek_char_ = -1;
}

bool HardwareSerial::waitConnected(uint32_t timeout_ms)
{
    uint32_t start = millis();
    while (!usb_cdc_is_connected()) {
        if ((uint32_t)(millis() - start) >= timeout_ms) {
            return false;
        }
        delay(20);
    }
    return true;
}

HardwareSerial::operator bool() const
{
    return usb_cdc_is_connected() != 0;
}

int HardwareSerial::available(void)
{
    int avail = (int)usb_cdc_rx_available();
    if (peek_char_ >= 0) {
        avail++;
    }
    return avail;
}

int HardwareSerial::peek(void)
{
    if (peek_char_ >= 0) {
        return peek_char_;
    }
    uint8_t b = 0U;
    if (usb_cdc_read(&b, 1U) == 1U) {
        peek_char_ = (int)b;
        return peek_char_;
    }
    return -1;
}

int HardwareSerial::read(void)
{
    if (peek_char_ >= 0) {
        int ch = peek_char_;
        peek_char_ = -1;
        return ch;
    }
    uint8_t b = 0U;
    if (usb_cdc_read(&b, 1U) == 1U) {
        return (int)b;
    }
    return -1;
}

void HardwareSerial::flush(void)
{
}

size_t HardwareSerial::write(uint8_t b)
{
    board_putc((char)b);
    return 1U;
}

size_t HardwareSerial::write(const uint8_t *buf, size_t len)
{
    if (buf == nullptr || len == 0U) {
        return 0U;
    }
    for (size_t i = 0U; i < len; i++) {
        board_putc((char)buf[i]);
    }
    return len;
}
