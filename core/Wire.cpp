#include "Wire.h"

TwoWire Wire;

void TwoWire::halfDelay(void)
{
    if (half_us_ > 0U) {
        delayMicroseconds(half_us_);
    }
}

void TwoWire::sdaHigh(void)
{
    pinMode(sda_pin_, INPUT_PULLUP);
}

void TwoWire::sdaLow(void)
{
    pinMode(sda_pin_, OUTPUT);
    digitalWrite(sda_pin_, LOW);
}

int TwoWire::sdaRead(void)
{
    return (digitalRead(sda_pin_) > 0) ? 1 : 0;
}

void TwoWire::sclHigh(void)
{
    pinMode(scl_pin_, INPUT_PULLUP);
    /* Support I2C clock stretching up to ~5 ms. */
    for (uint32_t i = 0U; i < 5000U; i++) {
        if (digitalRead(scl_pin_) > 0) {
            break;
        }
        delayMicroseconds(1U);
    }
}

void TwoWire::sclLow(void)
{
    pinMode(scl_pin_, OUTPUT);
    digitalWrite(scl_pin_, LOW);
}

bool TwoWire::begin(uint16_t sda_pin, uint16_t scl_pin, uint32_t frequency)
{
    /* Verify both pins are safe non-protected pads. */
    if (digitalRead(sda_pin) < 0 || digitalRead(scl_pin) < 0) {
        return false;
    }
    sda_pin_ = sda_pin;
    scl_pin_ = scl_pin;
    setClock(frequency);
    sdaHigh();
    sclHigh();
    halfDelay();
    active_ = true;
    in_tx_ = false;
    tx_len_ = 0U;
    rx_idx_ = 0U;
    rx_len_ = 0U;
    return true;
}

void TwoWire::end(void)
{
    if (!active_) {
        return;
    }
    sdaHigh();
    sclHigh();
    active_ = false;
    in_tx_ = false;
}

void TwoWire::setClock(uint32_t frequency)
{
    if (frequency < 10000U) {
        frequency = 10000U;
    }
    if (frequency > 400000U) {
        frequency = 400000U;
    }
    uint32_t half = 500000U / frequency;
    half_us_ = (half > 0U) ? half : 1U;
}

void TwoWire::i2cStart(void)
{
    sdaHigh();
    sclHigh();
    halfDelay();
    sdaLow();
    halfDelay();
    sclLow();
    halfDelay();
}

void TwoWire::i2cStop(void)
{
    sdaLow();
    halfDelay();
    sclHigh();
    halfDelay();
    sdaHigh();
    halfDelay();
}

bool TwoWire::i2cWriteByte(uint8_t b)
{
    for (int bit = 7; bit >= 0; bit--) {
        if ((b >> bit) & 1U) {
            sdaHigh();
        } else {
            sdaLow();
        }
        halfDelay();
        sclHigh();
        halfDelay();
        sclLow();
    }
    sdaHigh();
    halfDelay();
    sclHigh();
    halfDelay();
    bool ack = (sdaRead() == 0);
    sclLow();
    halfDelay();
    return ack;
}

uint8_t TwoWire::i2cReadByte(bool ack)
{
    uint8_t val = 0U;
    sdaHigh();
    for (int bit = 7; bit >= 0; bit--) {
        halfDelay();
        sclHigh();
        halfDelay();
        if (sdaRead() != 0) {
            val |= (uint8_t)(1U << bit);
        }
        sclLow();
    }
    if (ack) {
        sdaLow();
    } else {
        sdaHigh();
    }
    halfDelay();
    sclHigh();
    halfDelay();
    sclLow();
    sdaHigh();
    halfDelay();
    return val;
}

void TwoWire::beginTransmission(uint8_t address)
{
    tx_addr_ = address;
    tx_len_ = 0U;
    in_tx_ = true;
}

size_t TwoWire::write(uint8_t data)
{
    if (!in_tx_ || tx_len_ >= BUF_CAP) {
        return 0U;
    }
    tx_buf_[tx_len_++] = data;
    return 1U;
}

size_t TwoWire::write(const uint8_t *data, size_t quantity)
{
    if (!in_tx_ || data == nullptr) {
        return 0U;
    }
    size_t written = 0U;
    while (written < quantity && tx_len_ < BUF_CAP) {
        tx_buf_[tx_len_++] = data[written++];
    }
    return written;
}

uint8_t TwoWire::endTransmission(bool sendStop)
{
    if (!active_ || !in_tx_) {
        in_tx_ = false;
        return 4U;
    }
    in_tx_ = false;

    i2cStart();
    if (!i2cWriteByte((uint8_t)((tx_addr_ << 1) | 0U))) {
        i2cStop();
        return 2U; /* NACK on address */
    }

    for (size_t i = 0U; i < tx_len_; i++) {
        if (!i2cWriteByte(tx_buf_[i])) {
            i2cStop();
            return 3U; /* NACK on data */
        }
    }

    if (sendStop) {
        i2cStop();
    }
    tx_len_ = 0U;
    return 0U;
}

size_t TwoWire::requestFrom(uint8_t address, size_t quantity, bool sendStop)
{
    rx_idx_ = 0U;
    rx_len_ = 0U;
    if (!active_ || quantity == 0U) {
        return 0U;
    }
    if (quantity > BUF_CAP) {
        quantity = BUF_CAP;
    }

    i2cStart();
    if (!i2cWriteByte((uint8_t)((address << 1) | 1U))) {
        i2cStop();
        return 0U;
    }

    for (size_t i = 0U; i < quantity; i++) {
        bool ack = (i + 1U < quantity);
        rx_buf_[i] = i2cReadByte(ack);
    }

    if (sendStop) {
        i2cStop();
    }
    rx_len_ = quantity;
    return quantity;
}

int TwoWire::available(void)
{
    return (rx_idx_ < rx_len_) ? (int)(rx_len_ - rx_idx_) : 0;
}

int TwoWire::read(void)
{
    if (rx_idx_ >= rx_len_) {
        return -1;
    }
    return (int)rx_buf_[rx_idx_++];
}

int TwoWire::peek(void)
{
    if (rx_idx_ >= rx_len_) {
        return -1;
    }
    return (int)rx_buf_[rx_idx_];
}

void TwoWire::flush(void)
{
    rx_idx_ = 0U;
    rx_len_ = 0U;
}
