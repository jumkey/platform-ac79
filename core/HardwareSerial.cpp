#include "HardwareSerial.h"
#include "wl82_regs.h"

#define UART_CON0_TX_EN   (1U << 0)
#define UART_CON0_RX_EN   (1U << 1)
#define UART_CON0_CLR_TXP (1U << 13)
#define UART_CON0_CLR_RXP (1U << 12)
#define UART_CON0_TX_PND  (1U << 15)
#define UART_CON0_RX_PND  (1U << 14)

/* WL82 UART peripheral clock (48 MHz LSB/STD_48M). */
#define WL82_UART_CLK_HZ  48000000UL

UartSerial Serial1(1U);
UartSerial Serial2(2U);

UartSerial::UartSerial(uint8_t uart_nr)
    : uart_nr_(uart_nr)
{
}

void *UartSerial::regs(void) const
{
    return (uart_nr_ == 2U) ? (void *)JL_UART2 : (void *)JL_UART1;
}

void UartSerial::begin(uint32_t baud, uint32_t config, int8_t rx_pin, int8_t tx_pin)
{
    (void)config;
    (void)rx_pin;
    (void)tx_pin;

    if (baud == 0U) {
        baud = 115200U;
    }

    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    u->CON0 = UART_CON0_CLR_TXP | UART_CON0_CLR_RXP;
    u->CON1 = 0U;

    uint32_t div = (WL82_UART_CLK_HZ / (4UL * baud));
    if (div > 0UL) {
        div -= 1UL;
    }
    if (div > 0xFFFFUL) {
        div = 0xFFFFUL;
    }
    u->BAUD = (uint16_t)div;
    u->CON0 = UART_CON0_TX_EN | UART_CON0_RX_EN | UART_CON0_CLR_TXP | UART_CON0_CLR_RXP;

    rx_head_ = 0U;
    rx_tail_ = 0U;
    active_ = true;
}

void UartSerial::end(void)
{
    if (!active_) {
        return;
    }
    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    u->CON0 = UART_CON0_CLR_TXP | UART_CON0_CLR_RXP;
    active_ = false;
}

void UartSerial::pollRx(void)
{
    if (!active_) {
        return;
    }
    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    while (u->CON0 & UART_CON0_RX_PND) {
        uint8_t b = u->BUF;
        u->CON0 |= UART_CON0_CLR_RXP;
        uint16_t next = (uint16_t)((rx_head_ + 1U) & RX_BUF_MASK);
        if (next != rx_tail_) {
            rx_buf_[rx_head_] = b;
            rx_head_ = next;
        }
    }
}

int UartSerial::available(void)
{
    pollRx();
    return (int)((rx_head_ - rx_tail_) & RX_BUF_MASK);
}

int UartSerial::read(void)
{
    pollRx();
    if (rx_head_ == rx_tail_) {
        return -1;
    }
    uint8_t b = rx_buf_[rx_tail_];
    rx_tail_ = (uint16_t)((rx_tail_ + 1U) & RX_BUF_MASK);
    return (int)b;
}

int UartSerial::peek(void)
{
    pollRx();
    if (rx_head_ == rx_tail_) {
        return -1;
    }
    return (int)rx_buf_[rx_tail_];
}

void UartSerial::flush(void)
{
    if (!active_) {
        return;
    }
    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    for (uint32_t guard = 0U; guard < 100000U; guard++) {
        if (u->CON0 & UART_CON0_TX_PND) {
            break;
        }
    }
}

size_t UartSerial::write(uint8_t b)
{
    if (!active_) {
        return 0U;
    }
    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    u->CON0 |= UART_CON0_CLR_TXP;
    u->BUF = b;
    for (uint32_t guard = 0U; guard < 100000U; guard++) {
        if (u->CON0 & UART_CON0_TX_PND) {
            break;
        }
    }
    return 1U;
}

size_t UartSerial::write(const uint8_t *buffer, size_t size)
{
    if (!active_ || buffer == nullptr) {
        return 0U;
    }
    size_t sent = 0U;
    for (size_t i = 0U; i < size; i++) {
        sent += write(buffer[i]);
    }
    return sent;
}
