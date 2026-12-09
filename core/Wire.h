#ifndef AC79_CORE_WIRE_H
#define AC79_CORE_WIRE_H

#include "Arduino.h"
#include "Stream.h"
#include <stddef.h>
#include <stdint.h>

/**
 * Standard Arduino I2C master (TwoWire) over safe open-drain GPIOs.
 * Defaults to SDA=PIN_PC1, SCL=PIN_PC2 (confirmed free pads on Xiaodu PCB).
 */
class TwoWire : public Stream {
public:
    TwoWire() = default;

    bool begin(uint16_t sda_pin = PIN_PC1, uint16_t scl_pin = PIN_PC2,
               uint32_t frequency = 100000U);
    void end(void);
    void setClock(uint32_t frequency);

    void beginTransmission(uint8_t address);
    void beginTransmission(int address) { beginTransmission((uint8_t)address); }
    uint8_t endTransmission(bool sendStop = true);

    size_t requestFrom(uint8_t address, size_t quantity, bool sendStop = true);
    size_t requestFrom(int address, int quantity, int sendStop = 1)
    {
        return requestFrom((uint8_t)address, (size_t)((quantity > 0) ? quantity : 0), sendStop != 0);
    }

    size_t write(uint8_t data) override;
    size_t write(const uint8_t *data, size_t quantity) override;
    using Print::write;

    int available(void) override;
    int read(void) override;
    int peek(void) override;
    void flush(void) override;

private:
    enum { BUF_CAP = 128 };

    void sdaHigh(void);
    void sdaLow(void);
    int sdaRead(void);
    void sclHigh(void);
    void sclLow(void);
    void halfDelay(void);

    void i2cStart(void);
    void i2cStop(void);
    bool i2cWriteByte(uint8_t b);
    uint8_t i2cReadByte(bool ack);

    uint16_t sda_pin_ = PIN_PC1;
    uint16_t scl_pin_ = PIN_PC2;
    uint32_t half_us_ = 5U;
    bool active_ = false;
    bool in_tx_ = false;

    uint8_t tx_addr_ = 0U;
    uint8_t tx_buf_[BUF_CAP] = {0};
    size_t tx_len_ = 0U;

    uint8_t rx_buf_[BUF_CAP] = {0};
    size_t rx_idx_ = 0U;
    size_t rx_len_ = 0U;
};

extern TwoWire Wire;

#endif /* AC79_CORE_WIRE_H */
