#ifndef AC79_CORE_HARDWARESERIAL_H
#define AC79_CORE_HARDWARESERIAL_H

#include "Stream.h"
#include <stddef.h>
#include <stdint.h>

#define SERIAL_8N1 0x06U

/**
 * Independent hardware UART Stream wrapper for WL82 JL_UART1 (Serial1)
 * and JL_UART2 (Serial2), distinct from USB CDC / debug console Serial.
 */
class UartSerial : public Stream {
public:
    explicit UartSerial(uint8_t uart_nr);

    void begin(uint32_t baud, uint32_t config = SERIAL_8N1,
               int8_t rx_pin = -1, int8_t tx_pin = -1);
    void end(void);

    int available(void) override;
    int read(void) override;
    int peek(void) override;
    void flush(void) override;

    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buffer, size_t size) override;
    using Print::write;

    explicit operator bool() const { return active_; }

private:
    enum { RX_BUF_SIZE = 256, RX_BUF_MASK = RX_BUF_SIZE - 1 };

    void pollRx(void);
    void *regs(void) const;

    uint8_t uart_nr_;
    bool active_ = false;
    uint8_t rx_buf_[RX_BUF_SIZE] = {0};
    uint16_t rx_head_ = 0U;
    uint16_t rx_tail_ = 0U;
};

extern UartSerial Serial1;
extern UartSerial Serial2;

#endif /* AC79_CORE_HARDWARESERIAL_H */
