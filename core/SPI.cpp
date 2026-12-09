#include "SPI.h"

SPIClass SPI;

bool SPIClass::begin(uint16_t sck, uint16_t miso, uint16_t mosi, uint16_t ss)
{
    if (digitalRead(sck) < 0 || digitalRead(miso) < 0 || digitalRead(mosi) < 0) {
        return false;
    }
    if (ss != 0U && digitalRead(ss) < 0) {
        return false;
    }

    if (!mutex_inited_) {
        os_mutex_create(&lock_);
        mutex_inited_ = true;
    }

    sck_pin_ = sck;
    miso_pin_ = miso;
    mosi_pin_ = mosi;
    ss_pin_ = ss;

    pinMode(sck_pin_, OUTPUT);
    pinMode(mosi_pin_, OUTPUT);
    pinMode(miso_pin_, INPUT);
    if (ss_pin_ != 0U) {
        pinMode(ss_pin_, OUTPUT);
        digitalWrite(ss_pin_, HIGH);
    }

    uint8_t cpol = (data_mode_ == SPI_MODE2 || data_mode_ == SPI_MODE3) ? HIGH : LOW;
    digitalWrite(sck_pin_, cpol);
    digitalWrite(mosi_pin_, LOW);
    active_ = true;
    return true;
}

void SPIClass::end(void)
{
    if (!active_) {
        return;
    }
    pinMode(sck_pin_, INPUT);
    pinMode(mosi_pin_, INPUT);
    pinMode(miso_pin_, INPUT);
    if (ss_pin_ != 0U) {
        pinMode(ss_pin_, INPUT);
    }
    active_ = false;
}

void SPIClass::setBitOrder(uint8_t bitOrder)
{
    bit_order_ = bitOrder;
}

void SPIClass::setDataMode(uint8_t dataMode)
{
    data_mode_ = dataMode & 0x03U;
    if (active_) {
        uint8_t cpol = (data_mode_ == SPI_MODE2 || data_mode_ == SPI_MODE3) ? HIGH : LOW;
        digitalWrite(sck_pin_, cpol);
    }
}

void SPIClass::setFrequency(uint32_t freq_hz)
{
    if (freq_hz == 0U || freq_hz >= 500000U) {
        half_us_ = 0U;
    } else {
        half_us_ = 500000U / freq_hz;
    }
}

void SPIClass::beginTransaction(SPISettings settings)
{
    if (mutex_inited_) {
        os_mutex_pend(&lock_, 0);
    }
    setFrequency(settings.clock());
    setBitOrder(settings.bitOrder());
    setDataMode(settings.dataMode());
}

void SPIClass::endTransaction(void)
{
    if (mutex_inited_) {
        os_mutex_post(&lock_);
    }
}

uint8_t SPIClass::transfer(uint8_t data)
{
    if (!active_) {
        return 0U;
    }

    uint8_t cpol = (data_mode_ == SPI_MODE2 || data_mode_ == SPI_MODE3) ? 1U : 0U;
    uint8_t cpha = (data_mode_ == SPI_MODE1 || data_mode_ == SPI_MODE3) ? 1U : 0U;
    uint8_t rx = 0U;

    for (int i = 0; i < 8; i++) {
        int bit_idx = (bit_order_ == MSBFIRST) ? (7 - i) : i;
        uint8_t out_bit = (uint8_t)((data >> bit_idx) & 1U);

        if (cpha == 0U) {
            digitalWrite(mosi_pin_, out_bit);
            if (half_us_ > 0U) delayMicroseconds(half_us_);
            digitalWrite(sck_pin_, cpol ^ 1U);
            if (digitalRead(miso_pin_) > 0) {
                rx |= (uint8_t)(1U << bit_idx);
            }
            if (half_us_ > 0U) delayMicroseconds(half_us_);
            digitalWrite(sck_pin_, cpol);
        } else {
            digitalWrite(sck_pin_, cpol ^ 1U);
            digitalWrite(mosi_pin_, out_bit);
            if (half_us_ > 0U) delayMicroseconds(half_us_);
            digitalWrite(sck_pin_, cpol);
            if (digitalRead(miso_pin_) > 0) {
                rx |= (uint8_t)(1U << bit_idx);
            }
            if (half_us_ > 0U) delayMicroseconds(half_us_);
        }
    }

    return rx;
}

uint16_t SPIClass::transfer16(uint16_t data)
{
    if (bit_order_ == MSBFIRST) {
        uint8_t hi = transfer((uint8_t)(data >> 8));
        uint8_t lo = transfer((uint8_t)(data & 0xFFU));
        return (uint16_t)(((uint16_t)hi << 8) | lo);
    }
    uint8_t lo = transfer((uint8_t)(data & 0xFFU));
    uint8_t hi = transfer((uint8_t)(data >> 8));
    return (uint16_t)(((uint16_t)hi << 8) | lo);
}

void SPIClass::transfer(void *buf, size_t count)
{
    if (buf == nullptr || count == 0U) {
        return;
    }
    uint8_t *p = static_cast<uint8_t *>(buf);
    for (size_t i = 0U; i < count; i++) {
        p[i] = transfer(p[i]);
    }
}
