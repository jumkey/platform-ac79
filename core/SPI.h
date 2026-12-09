#ifndef AC79_CORE_SPI_H
#define AC79_CORE_SPI_H

#include "Arduino.h"
#include "osal.h"
#include <stddef.h>
#include <stdint.h>

#define SPI_MODE0 0x00U
#define SPI_MODE1 0x01U
#define SPI_MODE2 0x02U
#define SPI_MODE3 0x03U

class SPISettings {
public:
    SPISettings(uint32_t clock = 1000000U, uint8_t bitOrder = MSBFIRST, uint8_t dataMode = SPI_MODE0)
        : clock_(clock), bit_order_(bitOrder), data_mode_(dataMode) {}

    uint32_t clock(void) const { return clock_; }
    uint8_t bitOrder(void) const { return bit_order_; }
    uint8_t dataMode(void) const { return data_mode_; }

private:
    uint32_t clock_;
    uint8_t bit_order_;
    uint8_t data_mode_;
};

/**
 * Standard Arduino SPI master over safe GPIOs with thread-safe transactions.
 * Defaults to SCK=PIN_PC6, MISO=PIN_PC7, MOSI=PIN_PC8, SS=PIN_PC9.
 */
class SPIClass {
public:
    SPIClass() = default;

    bool begin(uint16_t sck = PIN_PC6, uint16_t miso = PIN_PC7,
               uint16_t mosi = PIN_PC8, uint16_t ss = PIN_PC9);
    void end(void);

    void beginTransaction(SPISettings settings);
    void endTransaction(void);

    uint8_t transfer(uint8_t data);
    uint16_t transfer16(uint16_t data);
    void transfer(void *buf, size_t count);

    void setBitOrder(uint8_t bitOrder);
    void setDataMode(uint8_t dataMode);
    void setFrequency(uint32_t freq_hz);

private:
    uint16_t sck_pin_ = PIN_PC6;
    uint16_t miso_pin_ = PIN_PC7;
    uint16_t mosi_pin_ = PIN_PC8;
    uint16_t ss_pin_ = PIN_PC9;

    uint32_t half_us_ = 1U;
    uint8_t bit_order_ = MSBFIRST;
    uint8_t data_mode_ = SPI_MODE0;
    bool active_ = false;
    bool mutex_inited_ = false;
    OS_MUTEX lock_;
};

extern SPIClass SPI;

#endif /* AC79_CORE_SPI_H */
