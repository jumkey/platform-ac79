#ifndef AC79_CORE_HARDWARESERIAL_H
#define AC79_CORE_HARDWARESERIAL_H

#include "Stream.h"
#include <stddef.h>
#include <stdint.h>

#define SERIAL_8N1 0x06U

/**
 * Independent hardware UART Stream wrapper for WL82 JL_UART1 (Serial1)
 * and JL_UART2 (Serial2), distinct from USB CDC / debug console Serial.
 *
 * Supports WL82 JL_IOMAP fixed port groups (e.g. Serial2 PC9/PC10) and
 * arbitrary Xiaodu-safe GPIO remapping via OUTPUT_CHANNEL / INPUT_CH crossbar,
 * with hardware RX interrupt ring buffer (IRQ_UART1_IDX / IRQ_UART2_IDX).
 */
class UartSerial : public Stream {
public:
    explicit UartSerial(uint8_t uart_nr);

    void begin(uint32_t baud, uint32_t config = SERIAL_8N1,
               int rx_pin = -1, int tx_pin = -1);
    void end(void);

    /**
     * Override RX/TX pins (AC79_PIN('C', 10) etc., or -1 to disable a direction).
     * If called while active, reconfigures pin mux immediately.
     * Returns false if a specified pin is invalid or blocked on Xiaodu PCB.
     */
    bool setPins(int rx_pin, int tx_pin);

    int rxPin(void) const { return rx_pin_; }
    int txPin(void) const { return tx_pin_; }
    uint32_t rxOverflowCount(void) const { return rx_overflow_; }

    int available(void) override;
    int read(void) override;
    int peek(void) override;
    void flush(void) override;

    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buffer, size_t size) override;
    using Print::write;

    explicit operator bool() const { return active_; }

    /* Called from WL82 UART1/UART2 hardware ISR. */
    void handleRxIrq(void);

private:
    enum { RX_BUF_SIZE = 256, RX_BUF_MASK = RX_BUF_SIZE - 1 };

    bool configurePinMux(int rx_pin, int tx_pin);
    void releasePinMux(void);
    void *regs(void) const;
    uint8_t irqIndex(void) const;

    uint8_t uart_nr_;
    bool active_ = false;
    bool using_fixed_group_ = false;
    uint32_t baud_ = 115200U;
    uint32_t config_ = SERIAL_8N1;
    int rx_pin_ = -1;
    int tx_pin_ = -1;
    uint8_t rx_buf_[RX_BUF_SIZE] = {0};
    volatile uint16_t rx_head_ = 0U;
    volatile uint16_t rx_tail_ = 0U;
    volatile uint32_t rx_overflow_ = 0U;
};

extern UartSerial Serial1;
extern UartSerial Serial2;

#endif /* AC79_CORE_HARDWARESERIAL_H */
