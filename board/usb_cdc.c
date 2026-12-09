/*
 * Non-blocking, FreeRTOS-safe USB Full-Speed CDC ACM console driver for WL82 USB0 (0x11800).
 *
 * Ported from hardware-verified fm1-bootloader/src/usb_cdc.c:
 *   - EP0 (Control, 64 B)
 *   - EP1 IN (0x81, CDC Notification, 8 B)
 *   - EP2 OUT (0x02, Bulk OUT, 64 B)
 *   - EP2 IN  (0x82, Bulk IN,  64 B)
 *
 * Console logs pushed via usb_cdc_putc()/usb_cdc_write() go into a non-blocking
 * 16 KiB SDRAM ring buffer so early boot logs are preserved before host open and
 * headless emulation (xiaodu) never stalls.
 */
#include "usb_cdc.h"
#include "board.h"
#include "wl82_regs.h"
#include "irq.h"
#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

#ifndef BIT
#define BIT(n) (1UL << (n))
#endif

/* MUSB indexed SIE registers (WL82 Full-Speed USB0). */
#define MUSB_FADDR      0x00U
#define MUSB_POWER      0x01U
#define MUSB_INTRTX1    0x02U
#define MUSB_INTRTX2    0x03U
#define MUSB_INTRRX1    0x04U
#define MUSB_INTRRX2    0x05U
#define MUSB_INTRUSB    0x06U
#define MUSB_INTRTX1E   0x07U
#define MUSB_INTRTX2E   0x08U
#define MUSB_INTRRX1E   0x09U
#define MUSB_INTRRX2E   0x0aU
#define MUSB_INTRUSBE   0x0bU
#define MUSB_INDEX      0x0eU
#define MUSB_TXMAXP     0x10U
#define MUSB_CSR0       0x11U
#define MUSB_TXCSR1     0x11U
#define MUSB_TXCSR2     0x12U
#define MUSB_RXMAXP     0x13U
#define MUSB_RXCSR1     0x14U
#define MUSB_RXCSR2     0x15U
#define MUSB_COUNT0     0x16U
#define MUSB_RXCOUNT1   0x16U
#define MUSB_RXCOUNT2   0x17U

/* CSR0 bits */
#define CSR0_RXPKTRDY      0x01U
#define CSR0_TXPKTRDY      0x02U
#define CSR0_SENTSTALL     0x04U
#define CSR0_DATAEND       0x08U
#define CSR0_SETUPEND      0x10U
#define CSR0_SENDSTALL     0x20U
#define CSR0_SVDRXPKTRDY   0x40U
#define CSR0_SVDSETUPEND   0x80U

/* TXCSR1 / RXCSR1 / INTRUSB bits */
#define TXCSR1_TXPKTRDY    0x01U
#define TXCSR1_CLRDATATOG  0x40U
#define RXCSR1_RXPKTRDY    0x01U
#define RXCSR1_FLUSHFIFO   0x10U
#define RXCSR1_CLRDATATOG  0x80U
#define INTRUSB_RESET      0x04U

/* JL_USB->CON1 bridge bits */
#define USB_SIE_READ       BIT(14)
#define USB_SIE_DONE       BIT(15)

#define SIE_WAIT_LIMIT     4096U

/* DMA endpoint buffers MUST be 4-byte aligned in internal SRAM (.bss). */
static uint8_t ep0_buf[68] __attribute__((aligned(4)));
static uint8_t ep1_tx[68]  __attribute__((aligned(4)));
static uint8_t ep2_tx[68]  __attribute__((aligned(4)));
static uint8_t ep2_rx[68]  __attribute__((aligned(4)));

/* 16 KiB TX ring buffer in SDRAM so early boot and burst logs fit without bloating SRAM. */
#define USB_CDC_TX_RING_SIZE 16384U
static uint8_t tx_ring[USB_CDC_TX_RING_SIZE] __attribute__((section(".sdram_bss")));
static volatile uint32_t tx_head;
static volatile uint32_t tx_tail;

/* 512 B RX ring buffer in SRAM. */
#define USB_CDC_RX_RING_SIZE 512U
static uint8_t rx_ring[USB_CDC_RX_RING_SIZE];
static volatile uint32_t rx_head;
static volatile uint32_t rx_tail;

/* Control transfer & CDC state. */
static const uint8_t *ep0_tx_ptr;
static uint32_t ep0_tx_rem;
static uint8_t ep0_tx_zlp;
static uint8_t ep0_rx_rem;
static uint8_t pending_addr;
static uint8_t addr_pending;
static uint8_t usb_sie_alive;
static uint8_t usb_config_val;
static uint8_t usb_dtr;
static uint8_t ep2_rx_pending;
static uint8_t ep2_tx_need_zlp;
static uint8_t reboot_requested;
static uint8_t reboot_saw_dtr_drop;
static TickType_t reboot_arm_tick;
static TickType_t reboot_dtr_drop_tick;

static uint8_t line_coding[7] = {
    0x00U, 0xc2U, 0x01U, 0x00U, /* 115200 bps */
    0x00U,                      /* 1 stop bit */
    0x00U,                      /* no parity */
    0x08U                       /* 8 data bits */
};

/* Standard USB Device Descriptor (CDC ACM, VID 0x4C4A / PID 0x4157 for App). */
static const uint8_t desc_device[18] = {
    18U, 1U,                    /* bLength, bDescriptorType (Device) */
    0x10U, 0x01U,               /* bcdUSB 1.10 */
    0x02U, 0x00U, 0x00U,        /* bDeviceClass=CDC, SubClass=0, Protocol=0 */
    64U,                        /* bMaxPacketSize0 */
    0x4aU, 0x4cU,               /* idVendor  0x4C4A (JieLi) */
    0x57U, 0x41U,               /* idProduct 0x4157 (AC79 OpenRTOS App CDC) */
    0x00U, 0x01U,               /* bcdDevice 1.00 */
    1U, 2U, 3U,                 /* iManufacturer, iProduct, iSerialNumber */
    1U                          /* bNumConfigurations */
};

/* Standard USB Configuration Descriptor (67 bytes: CDC Control + Data). */
static const uint8_t desc_config[67] = {
    /* Configuration Descriptor (9) */
    9U, 2U, 67U, 0U, 2U, 1U, 0U, 0x80U, 250U,
    /* Interface 0: CDC Control (9) */
    9U, 4U, 0U, 0U, 1U, 0x02U, 0x02U, 0x01U, 0U,
    /* CDC Header Functional Descriptor (5) */
    5U, 0x24U, 0x00U, 0x10U, 0x01U,
    /* CDC Call Management Functional Descriptor (5) */
    5U, 0x24U, 0x01U, 0x00U, 1U,
    /* CDC ACM Functional Descriptor (4) */
    4U, 0x24U, 0x02U, 0x02U,
    /* CDC Union Functional Descriptor (5) */
    5U, 0x24U, 0x06U, 0U, 1U,
    /* Endpoint 1 IN: Interrupt Notification (7) */
    7U, 5U, 0x81U, 0x03U, 8U, 0U, 16U,
    /* Interface 1: CDC Data (9) */
    9U, 4U, 1U, 0U, 2U, 0x0aU, 0x00U, 0x00U, 0U,
    /* Endpoint 2 OUT: Bulk OUT 64 B (7) */
    7U, 5U, 0x02U, 0x02U, 64U, 0U, 0U,
    /* Endpoint 2 IN: Bulk IN 64 B (7) */
    7U, 5U, 0x82U, 0x02U, 64U, 0U, 0U,
};

static const uint8_t desc_str0[] = { 4U, 3U, 0x09U, 0x04U };
static const uint8_t desc_str1[] = {
    12U, 3U, 'J', 0, 'i', 0, 'e', 0, 'L', 0, 'i', 0
};
static const uint8_t desc_str2[] = {
    36U, 3U, 'A', 0, 'C', 0, '7', 0, '9', 0, ' ', 0,
    'O', 0, 'p', 0, 'e', 0, 'n', 0, 'R', 0, 'T', 0, 'O', 0, 'S', 0, ' ', 0,
    'C', 0, 'D', 0, 'C', 0
};
static const uint8_t desc_str3[] = {
    18U, 3U, 'A', 0, 'C', 0, '7', 0, '9', 0, 'A', 0, 'P', 0, 'P', 0, '1', 0
};

static void sie_spin_delay(void)
{
    /* ~256 iterations at 360 MHz spaces back-to-back MUSB SIE accesses (~1-2 us). */
    for (volatile uint32_t i = 0; i < 256U; i++) {
        __asm__ volatile ("nop");
    }
}

static int sie_wait(void)
{
    for (uint32_t n = SIE_WAIT_LIMIT; n > 0U; --n) {
        if (JL_USB->CON1 & USB_SIE_DONE) {
            return 1;
        }
    }
    return 0;
}

static __attribute__((noinline)) void sie_start(uint32_t cmd)
{
    sie_spin_delay();
    JL_USB->CON1 = cmd;
    __asm__ volatile ("csync" ::: "memory");
}

static int sie_write(uint32_t reg, uint8_t val)
{
    if (!(JL_USB->CON0 & BIT(2))) {
        return 0;
    }
    sie_start(((reg & 0x3fU) << 8) | val);
    return sie_wait();
}

static uint8_t sie_read(uint32_t reg)
{
    if (!(JL_USB->CON0 & BIT(2))) {
        return 0U;
    }
    sie_start(((reg & 0x3fU) << 8) | USB_SIE_READ);
    if (sie_wait()) {
        return (uint8_t)JL_USB->CON1;
    }
    return 0U;
}

static void ep_configure(void)
{
    JL_USB->EP1_TADR = (uint32_t)(uintptr_t)ep1_tx;
    JL_USB->EP2_TADR = (uint32_t)(uintptr_t)ep2_tx;
    JL_USB->EP2_RADR = (uint32_t)(uintptr_t)ep2_rx;

    /* EP1 IN (CDC Notification) */
    sie_write(MUSB_INDEX, 1U);
    sie_write(MUSB_TXMAXP, 0xffU);
    sie_write(MUSB_TXCSR1, 0x48U); /* CLRDATATOG | FLUSHFIFO */
    sie_write(MUSB_TXCSR2, 0x00U);

    /* EP2 IN/OUT (CDC Data Bulk) */
    sie_write(MUSB_INDEX, 2U);
    sie_write(MUSB_TXMAXP, 0xffU);
    sie_write(MUSB_TXCSR1, 0x48U); /* CLRDATATOG | FLUSHFIFO */
    sie_write(MUSB_TXCSR2, 0x00U);
    sie_write(MUSB_RXMAXP, 0xffU);
    sie_write(MUSB_RXCSR1, 0x90U); /* CLRDATATOG | FLUSHFIFO */
    sie_write(MUSB_RXCSR2, 0x00U);
    sie_write(MUSB_INTRRX1E, 0x04U); /* EP2 RX interrupt */
    JL_USB->CON0 &= ~(BIT(20) | BIT(21));
    sie_write(MUSB_INDEX, 0U);
}

static void usb_bus_reset(void)
{
    ep0_tx_ptr = NULL;
    ep0_tx_rem = 0U;
    ep0_tx_zlp = 0U;
    ep0_rx_rem = 0U;
    pending_addr = 0U;
    addr_pending = 0U;
    usb_config_val = 0U;
    usb_dtr = 0U;
    ep2_rx_pending = 0U;
    ep2_tx_need_zlp = 0U;
    rx_head = 0U;
    rx_tail = 0U;

    sie_write(MUSB_FADDR, 0U);
    JL_USB->EP0_ADR = (uint32_t)(uintptr_t)ep0_buf;
    sie_write(MUSB_INTRUSBE, 0x07U);
    sie_write(MUSB_INTRTX1E, 0x01U);
    sie_write(MUSB_INTRRX1E, 0x00U);
    sie_write(MUSB_INDEX, 0U);
}

void usb_cdc_init(void)
{
    usb_sie_alive = 0U;
    usb_config_val = 0U;
    usb_dtr = 0U;
    reboot_requested = 0U;
    reboot_saw_dtr_drop = 0U;
    reboot_arm_tick = 0U;
    reboot_dtr_drop_tick = 0U;
    ep2_tx_need_zlp = 0U;

    /* Clean disconnect first so host always re-enumerates cleanly. */
    JL_USB->CON0 = 0U;
    JL_USB->CON1 = 0U;
    JL_USB_IO->CON0 = 0x0cU;
    if (xPortSchedulerStarted) {
        vTaskDelay(pdMS_TO_TICKS(80U));
    } else {
        for (volatile uint32_t i = 0; i < 600000U; i++) {
            __asm__ volatile ("nop");
        }
    }

    /* Select 48 MHz USB clock from PLL: CLK_CON1[1:0] = 0. */
    JL_CLK_CON1 &= ~3U;

    /* Program valid SRAM DMA addresses for EP0 and RX/TX endpoints first. */
    JL_USB->EP0_CNT = 0U;
    JL_USB->EP1_CNT = 0U;
    JL_USB->EP2_CNT = 0U;
    JL_USB->EP3_CNT = 0U;
    JL_USB->EP4_CNT = 0U;
    JL_USB->EP0_ADR  = (uint32_t)(uintptr_t)ep0_buf;
    JL_USB->EP1_TADR = (uint32_t)(uintptr_t)ep1_tx;
    JL_USB->EP1_RADR = (uint32_t)(uintptr_t)ep0_buf;
    JL_USB->EP2_TADR = (uint32_t)(uintptr_t)ep2_tx;
    JL_USB->EP2_RADR = (uint32_t)(uintptr_t)ep2_rx;
    JL_USB->EP3_RADR = (uint32_t)(uintptr_t)ep0_buf;
    JL_USB->EP4_RADR = (uint32_t)(uintptr_t)ep0_buf;

    /* Configure USB pads (matches fm1-bootloader usb_cdc.c / SDK). */
    JL_USB_IO->CON0 &= ~(BIT(8) | BIT(9) | BIT(11));
    JL_USB_IO->CON0 |= BIT(2) | BIT(3);
    JL_USB_IO->CON0 &= ~(BIT(6) | BIT(7));
    JL_USB_IO->CON0 |= BIT(10) | BIT(9);
    JL_USB_IO->CON0 &= ~BIT(11);
    JL_USB_IO->CON0 |= BIT(12);

    JL_USB->CON0 &= ~0x4035U;
    JL_USB->CON1 = 0U;
    JL_USB->CON0 |= BIT(0);
    JL_USB_IO->CON0 &= ~0xf0U;
    JL_USB_IO->CON0 |= 0x40U; /* D+ 1.5k pull-up: attach to bus */
    JL_USB->CON0 |= 0x3cU;    /* USB_NRST | TM1 | CID | SIE_ON */

    /* Probe SIE; in headless xiaodu with no USB host backend, sie_wait() times out cleanly. */
    if (!sie_write(MUSB_POWER, 0x60U)) { /* SOFTCONN | ISOUPDATE */
        usb_sie_alive = 0U;
        return;
    }

    usb_sie_alive = 1U;
    sie_write(MUSB_INTRUSBE, 0x07U);
    sie_write(MUSB_INTRTX1E, 0x01U);
    sie_write(MUSB_INTRTX2E, 0x00U);
    sie_write(MUSB_INTRRX1E, 0x00U);
    sie_write(MUSB_INTRRX2E, 0x00U);
    JL_USB->CON0 &= ~(0x1fU << 19);

    usb_bus_reset();
}

void usb_cdc_deinit(void)
{
    if (usb_sie_alive) {
        (void)sie_write(MUSB_POWER, 0x00U);
    }
    JL_USB->CON0 = 0U;
    JL_USB->CON1 = 0U;
    JL_USB_IO->CON0 = 0x0cU;
    usb_sie_alive = 0U;
    usb_config_val = 0U;
    usb_dtr = 0U;
}

static void ep0_send_next(void)
{
    uint32_t n = (ep0_tx_rem > 64U) ? 64U : ep0_tx_rem;
    uint8_t csr = CSR0_TXPKTRDY;

    if (ep0_tx_rem == 0U && ep0_tx_zlp) {
        __asm__ volatile ("csync" ::: "memory");
        JL_USB->EP0_ADR = (uint32_t)(uintptr_t)ep0_buf;
        JL_USB->EP0_CNT = 0U;
        sie_write(MUSB_INDEX, 0U);
        sie_write(MUSB_CSR0, (uint8_t)(CSR0_TXPKTRDY | CSR0_DATAEND));
        ep0_tx_zlp = 0U;
        ep0_tx_ptr = NULL;
        return;
    }
    if (n > 0U) {
        memcpy(ep0_buf, ep0_tx_ptr, n);
        ep0_tx_ptr += n;
        ep0_tx_rem -= n;
    }
    if (ep0_tx_rem == 0U && !ep0_tx_zlp) {
        csr |= CSR0_DATAEND;
        ep0_tx_ptr = NULL;
    }
    __asm__ volatile ("csync" ::: "memory");
    JL_USB->EP0_ADR = (uint32_t)(uintptr_t)ep0_buf;
    JL_USB->EP0_CNT = n;
    sie_write(MUSB_INDEX, 0U);
    sie_write(MUSB_CSR0, csr);
}

static void ep0_start_in(const uint8_t *data, uint32_t len, uint32_t wlen)
{
    ep0_tx_zlp = (len < wlen && len > 0U && (len & 63U) == 0U) ? 1U : 0U;
    if (len > wlen) {
        len = wlen;
    }
    ep0_tx_ptr = data;
    ep0_tx_rem = len;
    sie_write(MUSB_INDEX, 0U);
    sie_write(MUSB_CSR0, CSR0_SVDRXPKTRDY);
    ep0_send_next();
}

static void ep0_handle_setup(void)
{
    uint8_t bmReq = ep0_buf[0];
    uint8_t bReq  = ep0_buf[1];
    uint16_t wVal = (uint16_t)(ep0_buf[2] | ((uint16_t)ep0_buf[3] << 8));
    uint16_t wLen = (uint16_t)(ep0_buf[6] | ((uint16_t)ep0_buf[7] << 8));

    ep0_tx_ptr = NULL;
    ep0_tx_rem = 0U;
    ep0_tx_zlp = 0U;
    ep0_rx_rem = 0U;

    if ((bmReq & 0x60U) == 0x00U) {
        /* Standard device/interface/endpoint request */
        switch (bReq) {
        case 0x00U: { /* GET_STATUS */
            static const uint8_t zero2[2] = { 0U, 0U };
            ep0_start_in(zero2, 2U, wLen);
            return;
        }
        case 0x01U: /* CLEAR_FEATURE */
        case 0x03U: /* SET_FEATURE */
        case 0x0bU: /* SET_INTERFACE */
            sie_write(MUSB_INDEX, 0U);
            sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_DATAEND));
            return;
        case 0x05U: /* SET_ADDRESS */
            pending_addr = (uint8_t)(wVal & 0x7fU);
            addr_pending = 1U;
            sie_write(MUSB_INDEX, 0U);
            sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_DATAEND));
            return;
        case 0x06U: { /* GET_DESCRIPTOR */
            uint8_t dtype = (uint8_t)(wVal >> 8);
            uint8_t didx  = (uint8_t)(wVal & 0xffU);
            if (dtype == 1U) {
                ep0_start_in(desc_device, sizeof(desc_device), wLen);
                return;
            }
            if (dtype == 2U) {
                ep0_start_in(desc_config, sizeof(desc_config), wLen);
                return;
            }
            if (dtype == 3U) {
                if (didx == 0U) {
                    ep0_start_in(desc_str0, sizeof(desc_str0), wLen);
                    return;
                }
                if (didx == 1U) {
                    ep0_start_in(desc_str1, sizeof(desc_str1), wLen);
                    return;
                }
                if (didx == 2U) {
                    ep0_start_in(desc_str2, sizeof(desc_str2), wLen);
                    return;
                }
                if (didx == 3U) {
                    ep0_start_in(desc_str3, sizeof(desc_str3), wLen);
                    return;
                }
            }
            break;
        }
        case 0x08U: /* GET_CONFIGURATION */
            ep0_start_in(&usb_config_val, 1U, wLen);
            return;
        case 0x09U: /* SET_CONFIGURATION */
            if ((wVal & 0xffU) > 1U) {
                break;
            }
            usb_config_val = (uint8_t)(wVal & 0xffU);
            if (usb_config_val != 0U) {
                ep_configure();
            }
            sie_write(MUSB_INDEX, 0U);
            sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_DATAEND));
            return;
        case 0x0aU: { /* GET_INTERFACE */
            static const uint8_t iface0 = 0U;
            ep0_start_in(&iface0, 1U, wLen);
            return;
        }
        }
    } else if ((bmReq & 0x60U) == 0x20U) {
        /* CDC ACM Class request */
        switch (bReq) {
        case 0x20U: /* SET_LINE_CODING (7-byte OUT data stage) */
            sie_write(MUSB_INDEX, 0U);
            if (wLen > 0U) {
                ep0_rx_rem = (uint8_t)(wLen > 7U ? 7U : wLen);
                sie_write(MUSB_CSR0, CSR0_SVDRXPKTRDY);
            } else {
                sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_DATAEND));
            }
            return;
        case 0x21U: /* GET_LINE_CODING */
            ep0_start_in(line_coding, sizeof(line_coding), wLen);
            return;
        case 0x22U: /* SET_CONTROL_LINE_STATE (DTR/RTS) */ {
            uint8_t new_dtr = (uint8_t)(wVal & 1U);
            if (reboot_requested && new_dtr == 0U && !reboot_saw_dtr_drop) {
                reboot_saw_dtr_drop = 1U;
                reboot_dtr_drop_tick = xPortSchedulerStarted ? xTaskGetTickCount() : 0U;
            }
            usb_dtr = new_dtr;
            sie_write(MUSB_INDEX, 0U);
            sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_DATAEND));
            return;
        }
        }
    }

    /* Unsupported request: stall EP0. */
    sie_write(MUSB_INDEX, 0U);
    sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_SENDSTALL));
}

static int ep0_service(void)
{
    uint8_t csr;

    uint8_t was_addr_pending = addr_pending;
    if (addr_pending) {
        sie_write(MUSB_FADDR, pending_addr);
        addr_pending = 0U;
    }

    sie_write(MUSB_INDEX, 0U);
    csr = sie_read(MUSB_CSR0);

    if (csr & CSR0_SENTSTALL) {
        sie_write(MUSB_CSR0, 0U);
        ep0_tx_ptr = NULL;
        ep0_tx_rem = 0U;
        ep0_tx_zlp = 0U;
        ep0_rx_rem = 0U;
        return 1;
    }
    if (csr & CSR0_SETUPEND) {
        sie_write(MUSB_CSR0, CSR0_SVDSETUPEND);
        ep0_tx_ptr = NULL;
        ep0_tx_rem = 0U;
        ep0_tx_zlp = 0U;
        ep0_rx_rem = 0U;
    }

    if (ep0_tx_ptr != NULL || ep0_tx_zlp) {
        if (!(csr & CSR0_TXPKTRDY)) {
            ep0_send_next();
            return 1;
        }
        return 0;
    }

    if (!(csr & CSR0_RXPKTRDY)) {
        return was_addr_pending ? 1 : 0;
    }

    __asm__ volatile ("ssync" ::: "memory");
    if (ep0_rx_rem != 0U) {
        uint32_t n = ep0_rx_rem;
        if (n > sizeof(line_coding)) {
            n = sizeof(line_coding);
        }
        memcpy(line_coding, ep0_buf, n);
        ep0_rx_rem = 0U;
        sie_write(MUSB_INDEX, 0U);
        sie_write(MUSB_CSR0, (uint8_t)(CSR0_SVDRXPKTRDY | CSR0_DATAEND));

        uint32_t baud = (uint32_t)line_coding[0] |
                        ((uint32_t)line_coding[1] << 8) |
                        ((uint32_t)line_coding[2] << 16) |
                        ((uint32_t)line_coding[3] << 24);
        if (baud == 1200U && !reboot_requested) {
            reboot_requested = 1U;
            reboot_saw_dtr_drop = 0U;
            reboot_arm_tick = xPortSchedulerStarted ? xTaskGetTickCount() : 0U;
            reboot_dtr_drop_tick = reboot_arm_tick;
        }
    } else {
        ep0_handle_setup();
    }
    return 1;
}

static int ep2_rx_service(void)
{
    uint32_t csr, cnt;

    sie_write(MUSB_INDEX, 2U);
    csr = (uint32_t)sie_read(MUSB_RXCSR1) | ((uint32_t)sie_read(MUSB_RXCSR2) << 8);
    if (!(csr & RXCSR1_RXPKTRDY)) {
        ep2_rx_pending = 0U;
        return 0;
    }
    cnt = (uint32_t)sie_read(MUSB_RXCOUNT1) | ((uint32_t)sie_read(MUSB_RXCOUNT2) << 8);
    if (cnt > 64U) {
        cnt = 64U;
    }

    __asm__ volatile ("ssync" ::: "memory");
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t next = (rx_head + 1U) % USB_CDC_RX_RING_SIZE;
        if (next != rx_tail) {
            rx_ring[rx_head] = ep2_rx[i];
            rx_head = next;
        }
    }

    ep2_rx_pending = 0U;
    csr = (csr & ~0x164U) | RXCSR1_FLUSHFIFO;
    sie_write(MUSB_RXCSR1, (uint8_t)(csr & 0xffU));
    sie_write(MUSB_RXCSR2, (uint8_t)(csr >> 8));
    return 1;
}

static int ep2_tx_pump(void)
{
    if (usb_config_val == 0U || usb_dtr == 0U) {
        return 0;
    }
    if (tx_tail == tx_head && !ep2_tx_need_zlp) {
        return 0;
    }

    sie_write(MUSB_INDEX, 2U);
    uint8_t csr = sie_read(MUSB_TXCSR1);
    if (csr & TXCSR1_TXPKTRDY) {
        return 0;
    }
    if (csr & 0x80U) {
        sie_write(MUSB_TXCSR1, (uint8_t)(csr & ~0x80U));
    }

    if (tx_tail == tx_head && ep2_tx_need_zlp) {
        ep2_tx_need_zlp = 0U;
        __asm__ volatile ("csync" ::: "memory");
        JL_USB->EP2_TADR = (uint32_t)(uintptr_t)ep2_tx;
        JL_USB->EP2_CNT = 0U;
        sie_write(MUSB_INDEX, 2U);
        sie_write(MUSB_TXCSR1, (uint8_t)(sie_read(MUSB_TXCSR1) | TXCSR1_TXPKTRDY));
        return 1;
    }

    uint32_t count = 0U;
    local_irq_disable();
    while (count < 64U && tx_tail != tx_head) {
        ep2_tx[count++] = tx_ring[tx_tail];
        tx_tail = (tx_tail + 1U) % USB_CDC_TX_RING_SIZE;
    }
    int ring_empty = (tx_tail == tx_head);
    local_irq_enable();

    if (count == 0U) {
        return 0;
    }

    ep2_tx_need_zlp = (count == 64U && ring_empty) ? 1U : 0U;

    __asm__ volatile ("csync" ::: "memory");
    JL_USB->EP2_TADR = (uint32_t)(uintptr_t)ep2_tx;
    JL_USB->EP2_CNT = count;
    sie_write(MUSB_INDEX, 2U);
    sie_write(MUSB_TXCSR1, (uint8_t)(sie_read(MUSB_TXCSR1) | TXCSR1_TXPKTRDY));
    return 1;
}

void usb_cdc_poll(void)
{
    if (!usb_sie_alive) {
        return;
    }

    for (uint32_t pass = 0; pass < 16U; pass++) {
        int work = 0;

        if (JL_USB->CON0 & BIT(13)) {
            JL_USB->CON0 |= BIT(12);
        }
        uint8_t intr_usb = sie_read(MUSB_INTRUSB);
        uint8_t intr_tx  = sie_read(MUSB_INTRTX1);
        uint8_t intr_rx  = sie_read(MUSB_INTRRX1);

        if (intr_usb & INTRUSB_RESET) {
            usb_bus_reset();
            work = 1;
        }
        if ((intr_tx & 0x01U) || addr_pending || ep0_tx_ptr != NULL || ep0_tx_zlp || ep0_rx_rem != 0U) {
            if (ep0_service()) {
                work = 1;
            }
            if (addr_pending) {
                for (uint32_t wait = 0; wait < 3000U; wait++) {
                    if (sie_read(MUSB_INTRTX1) & 0x01U) {
                        if (ep0_service()) {
                            work = 1;
                        }
                        break;
                    }
                }
            }
        }
        if (((intr_rx & 0x04U) || ep2_rx_pending) && usb_config_val != 0U) {
            if (ep2_rx_service()) {
                work = 1;
            }
        }
        if (ep2_tx_pump()) {
            work = 1;
        }
        if (reboot_requested) {
            /*
             * Do NOT drop USB while the host is still finishing SET_LINE_CODING
             * / SET_CONTROL_LINE_STATE / close(): macOS AppleUSBCDC can kernel
             * panic if a control request fails mid-flight with kIOReturnNotResponding.
             * Wait until host closes port (DTR=0) + 80 ms settle, or 350 ms max.
             */
            int do_reboot = 0;
            if (xPortSchedulerStarted) {
                TickType_t now = xTaskGetTickCount();
                if (reboot_saw_dtr_drop && (now - reboot_dtr_drop_tick) >= pdMS_TO_TICKS(200U)) {
                    do_reboot = 1;
                } else if ((now - reboot_arm_tick) >= pdMS_TO_TICKS(500U)) {
                    do_reboot = 1;
                }
            } else {
                do_reboot = 1;
            }
            if (do_reboot) {
                reboot_requested = 0U;
                reboot_saw_dtr_drop = 0U;
                board_puts("[CDC] 1200 bps touch settled -> rebooting to bootloader\n");
                board_reboot_to_bootloader();
            }
        }
        if (!work) {
            break;
        }
    }
}

void usb_cdc_putc(char c)
{
    local_irq_disable();
    uint32_t next = (tx_head + 1U) % USB_CDC_TX_RING_SIZE;
    if (next != tx_tail) {
        tx_ring[tx_head] = (uint8_t)c;
        tx_head = next;
    }
    local_irq_enable();
}

size_t usb_cdc_write(const void *buf, size_t len)
{
    if (buf == NULL || len == 0U) {
        return 0U;
    }
    const uint8_t *p = (const uint8_t *)buf;
    size_t written = 0U;

    local_irq_disable();
    for (size_t i = 0; i < len; i++) {
        uint32_t next = (tx_head + 1U) % USB_CDC_TX_RING_SIZE;
        if (next == tx_tail) {
            break;
        }
        tx_ring[tx_head] = p[i];
        tx_head = next;
        written++;
    }
    local_irq_enable();
    return written;
}

size_t usb_cdc_rx_available(void)
{
    return (rx_head >= rx_tail) ? (rx_head - rx_tail)
                                : (USB_CDC_RX_RING_SIZE - rx_tail + rx_head);
}

size_t usb_cdc_read(void *buf, size_t max_len)
{
    if (buf == NULL || max_len == 0U) {
        return 0U;
    }
    uint8_t *dst = (uint8_t *)buf;
    size_t n = 0U;
    while (n < max_len && rx_tail != rx_head) {
        dst[n++] = rx_ring[rx_tail];
        rx_tail = (rx_tail + 1U) % USB_CDC_RX_RING_SIZE;
    }
    return n;
}

int usb_cdc_is_connected(void)
{
    return (usb_sie_alive && usb_config_val != 0U && usb_dtr != 0U) ? 1 : 0;
}

int usb_cdc_is_enumerating(void)
{
    if (!usb_sie_alive) {
        return 0;
    }
    return (usb_config_val == 0U || ep0_tx_ptr != NULL || ep0_tx_zlp ||
            ep0_rx_rem != 0U || addr_pending != 0U) ? 1 : 0;
}
