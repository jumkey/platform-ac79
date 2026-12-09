#ifndef AC79_CORE_SERIAL_H
#define AC79_CORE_SERIAL_H

#include "Stream.h"
#include <stddef.h>
#include <stdint.h>

/**
 * Arduino Stream-backed serial interface over AC79 UART + USB CDC-ACM.
 * 1200 bps SET_LINE_CODING automatically reboots into the CDC bootloader.
 */
class HardwareSerial : public Stream {
public:
    HardwareSerial() = default;

    void begin(uint32_t baud = 115200U);
    void end(void);
    bool waitConnected(uint32_t timeout_ms = 5000U);
    explicit operator bool() const;

    int available(void) override;
    int read(void) override;
    int peek(void) override;
    void flush(void) override;

    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buf, size_t len) override;
    using Print::write;

private:
    int peek_char_ = -1;
};

extern HardwareSerial Serial;

#endif /* AC79_CORE_SERIAL_H */
