#include "HardwareSerial.h"
#include "board_xiaodu.h"
#include "irq.h"
#include "pins_arduino.h"
#include "wl82_regs.h"

/* WL82 JL_UART_TypeDef->CON0 bit definitions (verified from WL82 SDK spec_uart). */
#define UART_CON0_TX_EN   (1U << 0)
#define UART_CON0_RX_EN   (1U << 1)
#define UART_CON0_TX_IE   (1U << 2)
#define UART_CON0_RX_IE   (1U << 3)
#define UART_CON0_DIVS    (1U << 4)
#define UART_CON0_OT_IE   (1U << 5)
#define UART_CON0_CLR_OTP (1U << 10)
#define UART_CON0_CLR_RXP (1U << 12)
#define UART_CON0_CLR_TXP (1U << 13)
#define UART_CON0_RX_PND  (1U << 14)
#define UART_CON0_TX_PND  (1U << 15)

/* WL82 UART peripheral clock (48 MHz LSB/STD_48M). */
#define WL82_UART_CLK_HZ  48000000UL

/* WL82 crossbar OUTPUT_CHANNEL signal codes (from WL82 SDK asm/gpio.h). */
#define IOMAP_OUT_SIG_UT1_TX  1U
#define IOMAP_OUT_SIG_UT2_TX  7U

/*
 * Dedicated crossbar channels per UART to avoid colliding with CH0 (boot/debug)
 * and leave CH3 free for other peripherals:
 *   UART1 -> OUTPUT_CHANNEL1 (CON3[23:20]), INPUT_CH1 (CON2[13:8])
 *   UART2 -> OUTPUT_CHANNEL2 (CON3[27:24]), INPUT_CH2 (CON2[21:16])
 */
#define UART1_XBAR_CH         1U
#define UART2_XBAR_CH         2U

UartSerial Serial1(1U);
UartSerial Serial2(2U);

static void uart1_rx_isr(void)
{
    Serial1.handleRxIrq();
}

static void uart2_rx_isr(void)
{
    Serial2.handleRxIrq();
}

/* ---- WL82 GPIO / IOMAP helpers ---- */

static bool decodePin(int pin, char &port_char, uint8_t &bit)
{
    if (pin < 0 || pin > 0xFFFF) {
        return false;
    }
    port_char = (char)((pin >> 8) & 0xFF);
    bit = (uint8_t)(pin & 0xFF);
    return true;
}

static JL_PORT_TypeDef *portRegs(char port_char)
{
    switch (port_char) {
    case 'A': return JL_PORTA;
    case 'B': return JL_PORTB;
    case 'C': return JL_PORTC;
    case 'H': return JL_PORTH;
    default:  return nullptr;
    }
}

/*
 * Convert AC79_PIN(port, bit) into WL82 IOMAP CON2 6-bit input-channel index.
 * Verified directly from WL82 SDK gpio_uart_rx_input:
 *   PA0..PA10 -> 0..10
 *   PB0..PB8  -> 11..19
 *   PC0..PC10 -> 20..30
 *   PH0..PH9  -> 41..50
 */
static int pinToInputChannelIndex(char port_char, uint8_t bit)
{
    switch (port_char) {
    case 'A': return (bit <= 10U) ? (int)bit : -1;
    case 'B': return (bit <= 8U)  ? (int)(bit + 11U) : -1;
    case 'C': return (bit <= 10U) ? (int)(bit + 20U) : -1;
    case 'H': return (bit <= 9U)  ? (int)(bit + 41U) : -1;
    default:  return -1;
    }
}

static bool validateSafePin(int pin)
{
    if (pin < 0) {
        return true; /* Unassigned direction */
    }
    char port_char = 0;
    uint8_t bit = 0U;
    if (!decodePin(pin, port_char, bit)) {
        return false;
    }
    if (pinToInputChannelIndex(port_char, bit) < 0) {
        return false;
    }
    return board_gpio_is_safe(port_char, bit) != 0;
}

/* Check if (tx_pin, rx_pin) matches a WL82 fixed hardware UART port group. */
static int matchFixedGroup(uint8_t uart_nr, int tx_pin, int rx_pin)
{
    if (uart_nr == 1U) {
        if (tx_pin == (int)AC79_PIN('H', 6) && rx_pin == (int)AC79_PIN('H', 7)) return 0;
        if (tx_pin == (int)AC79_PIN('C', 3) && rx_pin == (int)AC79_PIN('C', 4)) return 1;
        if (tx_pin == (int)AC79_PIN('B', 3) && rx_pin == (int)AC79_PIN('B', 4)) return 2;
        return -1;
    }
    if (uart_nr == 2U) {
        if (tx_pin == (int)AC79_PIN('H', 2) && rx_pin == (int)AC79_PIN('H', 3)) return 0;
        if (tx_pin == (int)PIN_PC9          && rx_pin == (int)PIN_PC10)        return 1;
        if (tx_pin == (int)AC79_PIN('B', 6) && rx_pin == (int)AC79_PIN('B', 7)) return 2;
        return -1;
    }
    return -1;
}

static void configPinFixedTx(int pin)
{
    char port_char = 0;
    uint8_t bit = 0U;
    if (!decodePin(pin, port_char, bit)) return;
    JL_PORT_TypeDef *p = portRegs(port_char);
    if (p == nullptr) return;
    uint32_t mask = 1UL << bit;
    p->PU  &= ~mask;
    p->PD  &= ~mask;
    p->OUT |= mask;
    p->DIR &= ~mask;
    p->DIE |= mask;
}

static void configPinRxPullUp(int pin)
{
    char port_char = 0;
    uint8_t bit = 0U;
    if (!decodePin(pin, port_char, bit)) return;
    JL_PORT_TypeDef *p = portRegs(port_char);
    if (p == nullptr) return;
    uint32_t mask = 1UL << bit;
    p->PD  &= ~mask;
    p->PU  |= mask;
    p->DIR |= mask;
    p->DIE |= mask;
}

/*
 * WL82 OUTPUT_CHANNEL1..3 pin mux electrical encoding (verified from gpio_output_channle):
 *   PU=1, PD=1, DIR=0, and {OUT, DIE} selects channel:
 *     CH1 -> OUT=0, DIE=1
 *     CH2 -> OUT=1, DIE=0
 *     CH3 -> OUT=1, DIE=1
 */
static void configPinCrossbarTx(int pin, uint8_t ch, uint8_t signal)
{
    char port_char = 0;
    uint8_t bit = 0U;
    if (!decodePin(pin, port_char, bit)) return;
    JL_PORT_TypeDef *p = portRegs(port_char);
    if (p == nullptr) return;

    uint32_t shift = (uint32_t)ch * 4U + 16U;
    JL_IOMAP->CON3 = (JL_IOMAP->CON3 & ~(0xFUL << shift)) | ((uint32_t)(signal & 0xFU) << shift);

    uint32_t mask = 1UL << bit;
    p->PU  |= mask;
    p->PD  |= mask;
    p->DIR &= ~mask;
    if (ch & 2U) {
        p->OUT |= mask;
    } else {
        p->OUT &= ~mask;
    }
    if (ch & 1U) {
        p->DIE |= mask;
    } else {
        p->DIE &= ~mask;
    }
}

static void configPinCrossbarRx(int pin, uint8_t uart_nr, uint8_t ch)
{
    char port_char = 0;
    uint8_t bit = 0U;
    if (!decodePin(pin, port_char, bit)) return;
    int idx = pinToInputChannelIndex(port_char, bit);
    if (idx < 0) return;

    /* CON3[uart_nr*4 + 2 : uart_nr*4] = 4 + ch selects INPUT_CH<ch> for this UART RX. */
    uint32_t rx_shift = (uint32_t)uart_nr * 4U;
    JL_IOMAP->CON3 = (JL_IOMAP->CON3 & ~(7UL << rx_shift)) | ((uint32_t)(4U + ch) << rx_shift);

    /* CON2[ch*8 + 5 : ch*8] = 6-bit GPIO index for INPUT_CH<ch>. */
    uint32_t ch_shift = (uint32_t)ch * 8U;
    JL_IOMAP->CON2 = (JL_IOMAP->CON2 & ~(0x3FUL << ch_shift)) | ((uint32_t)idx << ch_shift);

    configPinRxPullUp(pin);
}

static void resetPinHiZ(int pin)
{
    char port_char = 0;
    uint8_t bit = 0U;
    if (!decodePin(pin, port_char, bit)) return;
    JL_PORT_TypeDef *p = portRegs(port_char);
    if (p == nullptr) return;
    uint32_t mask = 1UL << bit;
    p->DIR |= mask;
    p->PU  &= ~mask;
    p->PD  &= ~mask;
    p->DIE &= ~mask;
}

/* ---- UartSerial implementation ---- */

UartSerial::UartSerial(uint8_t uart_nr)
    : uart_nr_(uart_nr)
{
}

void *UartSerial::regs(void) const
{
    return (uart_nr_ == 2U) ? (void *)JL_UART2 : (void *)JL_UART1;
}

uint8_t UartSerial::irqIndex(void) const
{
    return (uart_nr_ == 2U) ? IRQ_UART2_IDX : IRQ_UART1_IDX;
}

void UartSerial::releasePinMux(void)
{
    uint32_t rx_shift = (uint32_t)uart_nr_ * 4U;
    uint32_t io_en_bit = 1UL << (rx_shift + 3U);

    /* Disable fixed-group IO enable and clear RX input source selection. */
    JL_IOMAP->CON3 &= ~(io_en_bit | (7UL << rx_shift));

    if (!using_fixed_group_) {
        uint8_t ch = (uart_nr_ == 2U) ? UART2_XBAR_CH : UART1_XBAR_CH;
        uint32_t out_shift = (uint32_t)ch * 4U + 16U;
        JL_IOMAP->CON3 &= ~(0xFUL << out_shift);
    }

    if (tx_pin_ >= 0) {
        resetPinHiZ(tx_pin_);
    }
    if (rx_pin_ >= 0 && rx_pin_ != tx_pin_) {
        resetPinHiZ(rx_pin_);
    }
    using_fixed_group_ = false;
}

bool UartSerial::configurePinMux(int rx_pin, int tx_pin)
{
    if (!validateSafePin(rx_pin) || !validateSafePin(tx_pin)) {
        return false;
    }
    if (rx_pin >= 0 && tx_pin >= 0 && rx_pin == tx_pin) {
        return false;
    }

    releasePinMux();

    uint32_t rx_shift = (uint32_t)uart_nr_ * 4U;
    uint32_t io_en_bit = 1UL << (rx_shift + 3U);
    int fixed_grp = matchFixedGroup(uart_nr_, tx_pin, rx_pin);

    if (fixed_grp >= 0) {
        /* Use hardware fixed port group (matches WL82 SDK gpio_set_uart1/2). */
        if (uart_nr_ == 1U) {
            JL_IOMAP->CON1 = (JL_IOMAP->CON1 & ~(3UL << 2)) | ((uint32_t)fixed_grp << 2);
        } else {
            JL_IOMAP->CON1 = (JL_IOMAP->CON1 & ~(3UL << 14)) | ((uint32_t)fixed_grp << 14);
        }
        JL_IOMAP->CON3 = (JL_IOMAP->CON3 & ~(7UL << rx_shift)) | io_en_bit;
        configPinFixedTx(tx_pin);
        configPinRxPullUp(rx_pin);
        using_fixed_group_ = true;
    } else {
        /* Route TX/RX through WL82 OUTPUT_CHANNEL / INPUT_CH crossbar. */
        uint8_t ch = (uart_nr_ == 2U) ? UART2_XBAR_CH : UART1_XBAR_CH;
        uint8_t tx_sig = (uart_nr_ == 2U) ? IOMAP_OUT_SIG_UT2_TX : IOMAP_OUT_SIG_UT1_TX;

        JL_IOMAP->CON3 &= ~io_en_bit;
        if (tx_pin >= 0) {
            configPinCrossbarTx(tx_pin, ch, tx_sig);
        }
        if (rx_pin >= 0) {
            configPinCrossbarRx(rx_pin, uart_nr_, ch);
        }
        using_fixed_group_ = false;
    }

    rx_pin_ = rx_pin;
    tx_pin_ = tx_pin;
    return true;
}

bool UartSerial::setPins(int rx_pin, int tx_pin)
{
    if (!validateSafePin(rx_pin) || !validateSafePin(tx_pin)) {
        return false;
    }
    if (rx_pin >= 0 && tx_pin >= 0 && rx_pin == tx_pin) {
        return false;
    }
    if (!active_) {
        rx_pin_ = rx_pin;
        tx_pin_ = tx_pin;
        return true;
    }
    begin(baud_, config_, rx_pin, tx_pin);
    return active_;
}

void UartSerial::begin(uint32_t baud, uint32_t config, int rx_pin, int tx_pin)
{
    (void)config;

    if (baud == 0U) {
        baud = 115200U;
    }

    /* Resolve default safe pins on Xiaodu PCB when caller leaves both as -1. */
    int target_rx = rx_pin;
    int target_tx = tx_pin;
    if (target_rx < 0 && target_tx < 0) {
        if (rx_pin_ >= 0 || tx_pin_ >= 0) {
            target_rx = rx_pin_;
            target_tx = tx_pin_;
        } else if (uart_nr_ == 2U) {
            /* UART2 fixed group 1: PC9 TX / PC10 RX (both safe on Xiaodu PCB). */
            target_tx = (int)PIN_PC9;
            target_rx = (int)PIN_PC10;
        } else {
            /* UART1 crossbar default: PA1 TX / PA2 RX (both safe on Xiaodu PCB). */
            target_tx = (int)PIN_PA1;
            target_rx = (int)PIN_PA2;
        }
    }

    if (active_) {
        end();
    }

    if (!configurePinMux(target_rx, target_tx)) {
        active_ = false;
        return;
    }

    /* Select 48 MHz PLL clock for UART peripheral (JL_CLK_CON1[11:10] = 0b01). */
    JL_CLK_CON1 = (JL_CLK_CON1 & ~(3UL << 10)) | (1UL << 10);

    baud_ = baud;
    config_ = config;

    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    u->CON0 = UART_CON0_CLR_TXP | UART_CON0_CLR_RXP | UART_CON0_CLR_OTP;
    u->CON1 = 0U;

    /* Choose /4 or /3 divider for lowest baud rate error (matches WL82 SDK). */
    uint32_t ticks = WL82_UART_CLK_HZ / baud;
    uint32_t err4 = ticks % 4UL;
    uint32_t err3 = ticks % 3UL;
    uint16_t con0 = UART_CON0_CLR_TXP | UART_CON0_CLR_RXP | UART_CON0_CLR_OTP;
    uint32_t div = 0U;
    if (err3 < err4) {
        div = ticks / 3UL;
        con0 |= UART_CON0_DIVS;
    } else {
        div = ticks / 4UL;
    }
    if (div > 0UL) {
        div -= 1UL;
    }
    if (div > 0xFFFFUL) {
        div = 0xFFFFUL;
    }
    u->BAUD = (uint16_t)div;

    rx_head_ = 0U;
    rx_tail_ = 0U;
    rx_overflow_ = 0U;

    if (tx_pin_ >= 0) {
        con0 |= UART_CON0_TX_EN;
    }
    if (rx_pin_ >= 0) {
        con0 |= UART_CON0_RX_EN | UART_CON0_RX_IE;
        request_irq(irqIndex(), 2U, (uart_nr_ == 2U) ? uart2_rx_isr : uart1_rx_isr, 0U);
    }

    active_ = true;
    u->CON0 = con0;
}

void UartSerial::end(void)
{
    if (!active_) {
        return;
    }
    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    u->CON0 = UART_CON0_CLR_TXP | UART_CON0_CLR_RXP | UART_CON0_CLR_OTP;
    if (rx_pin_ >= 0) {
        unrequest_irq(irqIndex(), 0U);
    }
    releasePinMux();
    active_ = false;
}

void UartSerial::handleRxIrq(void)
{
    JL_UART_TypeDef *u = static_cast<JL_UART_TypeDef *>(regs());
    while (u->CON0 & UART_CON0_RX_PND) {
        uint8_t b = u->BUF;
        u->CON0 |= UART_CON0_CLR_RXP;
        uint16_t head = rx_head_;
        uint16_t next = (uint16_t)((head + 1U) & RX_BUF_MASK);
        if (next != rx_tail_) {
            rx_buf_[head] = b;
            rx_head_ = next;
        } else {
            rx_overflow_++;
        }
    }
}

int UartSerial::available(void)
{
    if (!active_) {
        return 0;
    }
    return (int)((rx_head_ - rx_tail_) & RX_BUF_MASK);
}

int UartSerial::read(void)
{
    if (!active_ || rx_head_ == rx_tail_) {
        return -1;
    }
    uint16_t tail = rx_tail_;
    uint8_t b = rx_buf_[tail];
    rx_tail_ = (uint16_t)((tail + 1U) & RX_BUF_MASK);
    return (int)b;
}

int UartSerial::peek(void)
{
    if (!active_ || rx_head_ == rx_tail_) {
        return -1;
    }
    return (int)rx_buf_[rx_tail_];
}

void UartSerial::flush(void)
{
    if (!active_ || tx_pin_ < 0) {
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
    if (!active_ || tx_pin_ < 0) {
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
    if (!active_ || tx_pin_ < 0 || buffer == nullptr) {
        return 0U;
    }
    size_t sent = 0U;
    for (size_t i = 0U; i < size; i++) {
        sent += write(buffer[i]);
    }
    return sent;
}
