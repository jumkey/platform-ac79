/*
 * Open-source stateless SPI0 NOR Flash RPC stub for JieLi WL82 (AC791N).
 * Runs from SRAM (0x01C10000) under Mask ROM USB BOT and returns cleanly via rts.
 */
#include <stdint.h>

#define RPC_HDR_ADDR   0x01C11000UL
#define RPC_DATA_ADDR  0x01C11020UL
#define RPC_MAX_LEN    16384U

#define RPC_MAGIC_REQ  0x52504331UL /* "RPC1" */
#define RPC_MAGIC_OK   0x4F4B4159UL /* "OKAY" */
#define RPC_MAGIC_ERR  0x45525221UL /* "ERR!" */

#define RPC_CMD_HOLD_PC0      1U
#define RPC_CMD_READ_JEDEC_ID 2U
#define RPC_CMD_READ_FLASH    3U
#define RPC_CMD_ERASE_FLASH   4U
#define RPC_CMD_WRITE_FLASH   5U

#define ERR_BAD_MAGIC   0xE000U
#define ERR_BAD_CRC     0xE001U
#define ERR_WRITE_PROT  0xE002U
#define ERR_BAD_ALIGN   0xE003U
#define ERR_BAD_LEN     0xE004U
#define ERR_WIP_TIMEOUT 0xE005U
#define ERR_VERIFY_CRC  0xE006U
#define ERR_BAD_CMD     0xE0FFU

/* SPI0 Port A GPIO mapping on WL82 (AC791N) */
#define PIN_CS    (1U << 0) /* PD0 */
#define PIN_DI    (1U << 1) /* PD1 (MISO) */
#define PIN_WP    (1U << 2) /* PD2 */
#define PIN_HOLD  (1U << 3) /* PD3 */
#define PIN_CLK   (1U << 4) /* PD4 */
#define PIN_DO    (1U << 5) /* PD5 (MOSI) */

typedef struct {
    volatile uint32_t magic;
    volatile uint32_t cmd;
    volatile uint32_t addr;
    volatile uint32_t len;
    volatile uint32_t result0;
    volatile uint32_t result1;
    volatile uint32_t rsv0;
    volatile uint32_t rsv1;
} rpc_hdr_t;

typedef struct {
    volatile uint32_t CON;
    volatile uint32_t BAUD;
    volatile uint32_t BUF;
    volatile uint32_t ADR;
    volatile uint32_t CNT;
} jl_spi_regs_t;

typedef struct {
    volatile uint32_t PMU_CON;
    volatile uint32_t RTC_CON;
    volatile uint32_t SPI_CON;
    volatile uint32_t SPI_DAT;
} jl_p33_regs_t;

typedef struct {
    volatile uint32_t OUT;
    volatile uint32_t IN;
    volatile uint32_t DIR;
    volatile uint32_t DIE;
    volatile uint32_t PU;
    volatile uint32_t PD;
    volatile uint32_t HD0;
    volatile uint32_t HD;
    volatile uint32_t DIEH;
} jl_port_regs_t;

#define JL_SPI0       ((jl_spi_regs_t *)0x00011C00UL)
#define JL_P33        ((jl_p33_regs_t *)0x00013E00UL)
#define JL_SFC_CON    (*(volatile uint32_t *)0x00040200UL)
#define JL_CACHE_CON  (*(volatile uint32_t *)0x01EEE008UL)
#define JL_PORTC      ((jl_port_regs_t *)0x00050080UL)
#define JL_PORTD      ((jl_port_regs_t *)0x000500C0UL)
#define JL_IOMAP_CON0 (*(volatile uint32_t *)0x0005101CUL)
#define JL_IOMAP_CON1 (*(volatile uint32_t *)0x00051020UL)

typedef struct {
    uint32_t icfg;
    uint32_t cache_con;
    uint32_t sfc_con;
    uint32_t iomap0;
    uint32_t iomap1;
    uint32_t spi0_con;
    uint32_t spi0_baud;
    uint32_t pd_out;
    uint32_t pd_dir;
    uint32_t pd_die;
    uint32_t pd_pu;
    uint32_t pd_pd;
    uint32_t pd_hd;
} spi_guard_t;

static inline void csync(void)
{
    __asm__ volatile ("csync" ::: "memory");
}

static inline uint32_t read_icfg(void)
{
    uint32_t val;
    __asm__ volatile ("%0 = icfg" : "=r"(val));
    return val;
}

static inline void write_icfg(uint32_t val)
{
    __asm__ volatile ("icfg = %0" :: "r"(val) : "memory");
}

static inline void tiny_delay(uint32_t n)
{
    while (n--) {
        __asm__ volatile ("nop");
    }
}

static uint8_t p33_buf(uint8_t val)
{
    JL_P33->SPI_CON |= 0x0cU;
    JL_P33->SPI_DAT = val;
    JL_P33->SPI_CON |= (1U << 4);
    for (uint32_t guard = 0U; guard < 4096U; guard++) {
        if ((JL_P33->SPI_CON & (1U << 1)) == 0U) {
            break;
        }
    }
    return (uint8_t)JL_P33->SPI_DAT;
}

static void p33_wdt_feed(void)
{
    JL_P33->SPI_CON |= 1U;
    (void)p33_buf(0x20U);
    (void)p33_buf(0x80U);
    (void)p33_buf(1U << 6);
    JL_P33->SPI_CON &= ~1U;
}

static uint32_t crc32_ieee(const uint8_t *buf, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFUL;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (uint32_t b = 0; b < 8U; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320UL & mask);
        }
    }
    return crc ^ 0xFFFFFFFFUL;
}

static inline void spi_cs(int high)
{
    if (high) {
        JL_PORTD->OUT |= PIN_CS;
    } else {
        JL_PORTD->OUT &= ~PIN_CS;
    }
    csync();
    tiny_delay(16U);
}

static uint8_t spi_xfer(uint8_t tx, int receive)
{
    if (receive) {
        JL_SPI0->CON |= (1U << 12);
        JL_SPI0->BUF = 0xFFU;
    } else {
        JL_SPI0->CON &= ~(1U << 12);
        JL_SPI0->BUF = tx;
    }
    csync();
    csync();
    while (!(JL_SPI0->CON & (1U << 15))) {
    }
    JL_SPI0->CON |= (1U << 14);
    return (uint8_t)(JL_SPI0->BUF & 0xFFU);
}

static void spi_send_cmd_addr(uint8_t cmd, uint32_t addr)
{
    (void)spi_xfer(cmd, 0);
    (void)spi_xfer((uint8_t)(addr >> 16), 0);
    (void)spi_xfer((uint8_t)(addr >> 8), 0);
    (void)spi_xfer((uint8_t)addr, 0);
}

static uint8_t spi_read_reg(uint8_t cmd)
{
    spi_cs(0);
    (void)spi_xfer(cmd, 0);
    uint8_t v = spi_xfer(0xFFU, 1);
    spi_cs(1);
    return v;
}

static inline void spi_set_con(uint32_t con)
{
    JL_SPI0->CON = (con & 0xFFU) | (1U << 14) | (1U << 0);
    csync();
}

static void spi_write_enable(uint32_t tx_con, uint32_t rx_con)
{
    spi_set_con(tx_con);
    spi_cs(0);
    (void)spi_xfer(0x06U, 0);
    spi_cs(1);
    spi_set_con(rx_con);
}

static int spi_wait_wip(uint32_t max_polls, uint32_t *out_polls)
{
    for (uint32_t i = 0; i < max_polls; i++) {
        uint8_t sr1 = spi_read_reg(0x05U);
        if ((sr1 & 1U) == 0U) {
            if (out_polls) {
                *out_polls = i;
            }
            return 0;
        }
        if ((i & 0x3FU) == 0U) {
            p33_wdt_feed();
        }
        tiny_delay(2000U);
    }
    if (out_polls) {
        *out_polls = max_polls;
    }
    return -1;
}

static void spi_enter(spi_guard_t *g, uint32_t spi_con_override)
{
    g->icfg      = read_icfg();
    __asm__ volatile ("cli" ::: "memory");

    g->cache_con = JL_CACHE_CON;
    g->sfc_con   = JL_SFC_CON;
    g->iomap0    = JL_IOMAP_CON0;
    g->iomap1    = JL_IOMAP_CON1;
    g->spi0_con  = JL_SPI0->CON;
    g->spi0_baud = JL_SPI0->BAUD;
    g->pd_out    = JL_PORTD->OUT;
    g->pd_dir    = JL_PORTD->DIR;
    g->pd_die    = JL_PORTD->DIE;
    g->pd_pu     = JL_PORTD->PU;
    g->pd_pd     = JL_PORTD->PD;
    g->pd_hd     = JL_PORTD->HD;

    JL_CACHE_CON &= ~(1U << 8);
    JL_SFC_CON = 0U;
    csync();

    JL_IOMAP_CON0 &= ~(1U << 5);
    JL_IOMAP_CON1 &= ~(1U << 1);

    JL_PORTD->PD  &= ~0x3FU;
    JL_PORTD->DIE |= 0x3FU;
    JL_PORTD->PU  |= PIN_DI;
    JL_PORTD->HD  |= PIN_CLK;
    JL_PORTD->OUT  = (JL_PORTD->OUT & ~(PIN_CLK | PIN_DO)) | PIN_CS | PIN_WP | PIN_HOLD;
    JL_PORTD->DIR  = (JL_PORTD->DIR & ~(PIN_CS | PIN_WP | PIN_HOLD | PIN_CLK | PIN_DO)) | PIN_DI;
    csync();

    uint32_t rx_con = (spi_con_override != 0U) ? (spi_con_override & 0xFFU) : 0x28U;
    JL_SPI0->BAUD = 7U;
    spi_set_con(rx_con);

    /* Exit continuous read (4x 0xFF) and Release Power-Down (0xAB). */
    spi_cs(0);
    for (int i = 0; i < 4; i++) {
        (void)spi_xfer(0xFFU, 0);
    }
    spi_cs(1);
    spi_cs(0);
    (void)spi_xfer(0xABU, 0);
    spi_cs(1);
    tiny_delay(1000U);
}

static void spi_exit(const spi_guard_t *g)
{
    spi_cs(1);
    JL_SPI0->CON  = 0U;
    JL_PORTD->OUT = g->pd_out;
    JL_PORTD->DIR = g->pd_dir;
    JL_PORTD->DIE = g->pd_die;
    JL_PORTD->PU  = g->pd_pu;
    JL_PORTD->PD  = g->pd_pd;
    JL_PORTD->HD  = g->pd_hd;
    JL_IOMAP_CON1 = g->iomap1;
    JL_IOMAP_CON0 = g->iomap0;
    JL_SPI0->BAUD = g->spi0_baud;
    JL_SPI0->CON  = g->spi0_con;
    csync();
    JL_SFC_CON    = g->sfc_con;
    JL_CACHE_CON  = g->cache_con;
    csync();
    write_icfg(g->icfg);
}

static uint32_t fail_hdr(rpc_hdr_t *hdr, uint32_t err_code, uint32_t info)
{
    hdr->result0 = err_code;
    hdr->result1 = info;
    hdr->magic   = RPC_MAGIC_ERR;
    return err_code;
}

__attribute__((section(".text.entry")))
uint32_t _start(uint32_t arg)
{
    (void)arg;
    rpc_hdr_t *hdr = (rpc_hdr_t *)RPC_HDR_ADDR;
    if (hdr->magic != RPC_MAGIC_REQ) {
        return fail_hdr(hdr, ERR_BAD_MAGIC, hdr->magic);
    }

    uint32_t cmd = hdr->cmd;
    uint32_t spi_con_override = (hdr->rsv0 >> 8) & 0xFFU;
    uint32_t rx_con = (spi_con_override != 0U) ? spi_con_override : 0x28U;
    uint32_t tx_con = (spi_con_override != 0U) ? spi_con_override : 0x6CU;

    if (cmd == RPC_CMD_HOLD_PC0) {
        JL_PORTC->PD  &= ~1U;
        JL_PORTC->PU  |= 1U;
        JL_PORTC->HD  |= 1U;
        JL_PORTC->OUT |= 1U;
        JL_PORTC->DIR &= ~1U;
        JL_PORTC->DIE |= 1U;
        hdr->result0 = JL_PORTC->OUT;
        hdr->result1 = 0U;
        hdr->magic = RPC_MAGIC_OK;
        return 0U;
    }

    if (cmd == RPC_CMD_READ_JEDEC_ID) {
        spi_guard_t g;
        spi_enter(&g, spi_con_override);
        spi_cs(0);
        (void)spi_xfer(0x9FU, 0);
        uint32_t b0 = spi_xfer(0xFFU, 1);
        uint32_t b1 = spi_xfer(0xFFU, 1);
        uint32_t b2 = spi_xfer(0xFFU, 1);
        spi_cs(1);

        uint32_t sr1 = spi_read_reg(0x05U);
        uint32_t sr2 = spi_read_reg(0x35U);
        uint32_t sr3 = spi_read_reg(0x15U);
        spi_exit(&g);

        uint32_t jedec = (b0 << 16) | (b1 << 8) | b2;
        hdr->result0 = jedec;
        hdr->result1 = (b2 >= 10U && b2 <= 28U) ? (1UL << b2) : 0U;
        hdr->rsv0    = 2U;
        hdr->rsv1    = (sr3 << 16) | (sr2 << 8) | sr1;
        hdr->magic   = RPC_MAGIC_OK;
        return 0U;
    }

    if (cmd == RPC_CMD_READ_FLASH) {
        uint32_t addr = hdr->addr;
        uint32_t len  = hdr->len;
        uint32_t fast = (hdr->rsv0 >> 4) & 1U;
        if (len > RPC_MAX_LEN) {
            len = RPC_MAX_LEN;
        }
        uint8_t *dst = (uint8_t *)RPC_DATA_ADDR;

        spi_guard_t g;
        spi_enter(&g, spi_con_override);
        spi_cs(0);
        spi_send_cmd_addr(fast ? 0x0BU : 0x03U, addr);
        if (fast) {
            (void)spi_xfer(0xFFU, 0);
        }
        for (uint32_t i = 0; i < len; i++) {
            dst[i] = spi_xfer(0xFFU, 1);
            if ((i & 0x3FFU) == 0U) {
                p33_wdt_feed();
            }
        }
        spi_cs(1);
        spi_exit(&g);

        hdr->result0 = len;
        hdr->result1 = 0U;
        hdr->rsv1    = 0U;
        hdr->magic   = RPC_MAGIC_OK;
        return 0U;
    }

    if (cmd == RPC_CMD_ERASE_FLASH) {
        uint32_t addr = hdr->addr;
        uint32_t len  = hdr->len;

        uint8_t erase_cmd;
        if (len == 4096U && (addr & 0xFFFU) == 0U) {
            erase_cmd = 0x20U;
        } else if (len == 65536U && (addr & 0xFFFFU) == 0U) {
            erase_cmd = 0xD8U;
        } else {
            return fail_hdr(hdr, ERR_BAD_ALIGN, len);
        }

        spi_guard_t g;
        spi_enter(&g, spi_con_override);

        uint8_t sr1 = spi_read_reg(0x05U);
        if (sr1 & 0x1CU) {
            spi_exit(&g);
            return fail_hdr(hdr, ERR_WRITE_PROT, sr1);
        }

        spi_write_enable(tx_con, rx_con);
        uint8_t sr1_wren = spi_read_reg(0x05U);
        spi_set_con(tx_con);
        spi_cs(0);
        spi_send_cmd_addr(erase_cmd, addr);
        spi_cs(1);
        spi_set_con(rx_con);

        uint32_t wip_polls = 0U;
        if (spi_wait_wip(200000U, &wip_polls) != 0) {
            spi_exit(&g);
            return fail_hdr(hdr, ERR_WIP_TIMEOUT, addr);
        }
        uint8_t sr1_after = spi_read_reg(0x05U);

        spi_cs(0);
        spi_send_cmd_addr(0x03U, addr);
        uint32_t b0 = spi_xfer(0xFFU, 1);
        uint32_t b1 = spi_xfer(0xFFU, 1);
        uint32_t b2 = spi_xfer(0xFFU, 1);
        uint32_t b3 = spi_xfer(0xFFU, 1);
        spi_cs(1);
        uint32_t first4 = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;

        spi_exit(&g);
        if (first4 != 0xFFFFFFFFUL) {
            hdr->rsv0 = ((wip_polls & 0xFFFFU) << 16) | ((uint32_t)sr1_wren << 8) | sr1_after;
            return fail_hdr(hdr, ERR_VERIFY_CRC, first4);
        }
        hdr->result0 = len;
        hdr->result1 = first4;
        hdr->magic   = RPC_MAGIC_OK;
        return 0U;
    }

    if (cmd == RPC_CMD_WRITE_FLASH) {
        uint32_t addr     = hdr->addr;
        uint32_t len      = hdr->len;
        uint32_t host_crc = hdr->rsv1;
        if (len == 0U || len > RPC_MAX_LEN) {
            return fail_hdr(hdr, ERR_BAD_LEN, len);
        }

        const uint8_t *src = (const uint8_t *)RPC_DATA_ADDR;
        uint32_t sram_crc = crc32_ieee(src, len);
        if (sram_crc != host_crc) {
            return fail_hdr(hdr, ERR_BAD_CRC, sram_crc);
        }

        spi_guard_t g;
        spi_enter(&g, spi_con_override);

        uint8_t sr1 = spi_read_reg(0x05U);
        if (sr1 & 0x1CU) {
            spi_exit(&g);
            return fail_hdr(hdr, ERR_WRITE_PROT, sr1);
        }

        uint32_t cur = addr;
        uint32_t off = 0U;
        uint32_t rem = len;
        while (rem > 0U) {
            uint32_t page_room = 256U - (cur & 0xFFU);
            uint32_t chunk = (rem < page_room) ? rem : page_room;

            int all_ff = 1;
            for (uint32_t i = 0; i < chunk; i++) {
                if (src[off + i] != 0xFFU) {
                    all_ff = 0;
                    break;
                }
            }

            if (!all_ff) {
                spi_write_enable(tx_con, rx_con);
                spi_set_con(tx_con);
                spi_cs(0);
                spi_send_cmd_addr(0x02U, cur);
                for (uint32_t i = 0; i < chunk; i++) {
                    (void)spi_xfer(src[off + i], 0);
                }
                spi_cs(1);
                spi_set_con(rx_con);
                if (spi_wait_wip(20000U, 0) != 0) {
                    spi_exit(&g);
                    return fail_hdr(hdr, ERR_WIP_TIMEOUT, cur);
                }
            }

            cur += chunk;
            off += chunk;
            rem -= chunk;
        }

        uint8_t *rb = (uint8_t *)RPC_DATA_ADDR;
        spi_cs(0);
        spi_send_cmd_addr(0x03U, addr);
        for (uint32_t i = 0; i < len; i++) {
            rb[i] = spi_xfer(0xFFU, 1);
            if ((i & 0x3FFU) == 0U) {
                p33_wdt_feed();
            }
        }
        spi_cs(1);
        spi_exit(&g);

        uint32_t rb_crc = crc32_ieee(rb, len);
        if (rb_crc != host_crc) {
            hdr->rsv0 = ((uint32_t)rb[0] << 16) | ((uint32_t)rb[1] << 8) | (uint32_t)rb[2];
            return fail_hdr(hdr, ERR_VERIFY_CRC, rb_crc);
        }

        hdr->result0 = len;
        hdr->result1 = rb_crc;
        hdr->magic   = RPC_MAGIC_OK;
        return 0U;
    }

    return fail_hdr(hdr, ERR_BAD_CMD, cmd);
}
