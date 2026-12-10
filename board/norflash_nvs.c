#include "norflash_nvs.h"
#include "wl82_regs.h"
#include "FreeRTOS.h"
#include "task.h"
#include <string.h>

typedef struct {
    volatile uint32_t CON;
    volatile uint32_t BAUD;
    volatile uint32_t BUF;
    volatile uint32_t ADR;
    volatile uint32_t CNT;
} jl_spi_regs_t;

#define NVS_JL_SPI0         ((jl_spi_regs_t *)0x00011c00UL)
#define NVS_CACHE_CON       (*(volatile uint32_t *)0x01eee008UL)
#define NVS_IOMAP_CON0      (*(volatile uint32_t *)0x0005101cUL)
#define NVS_IOMAP_CON1      (*(volatile uint32_t *)0x00051020UL)

#define NVS_RAM_CODE        __attribute__((section(".ram_code"), noinline))
#define NVS_ALWAYS_INLINE   static inline __attribute__((always_inline))

/* Scratch buffer in internal SRAM so callers may pass Flash .rodata or SDRAM pointers. */
static uint8_t s_nvs_sram_buf[256];

typedef struct {
    uint32_t icfg;
    uint32_t sfc_con;
    uint32_t iomap0;
    uint32_t iomap1;
    uint32_t pd_dir;
    uint32_t pd_out;
} nvs_flash_guard_t;

NVS_ALWAYS_INLINE void nvs_csync(void)
{
    __asm__ volatile ("csync" ::: "memory");
}

NVS_ALWAYS_INLINE uint32_t nvs_read_icfg(void)
{
    uint32_t val;
    __asm__ volatile ("%0 = icfg" : "=r"(val));
    return val;
}

NVS_ALWAYS_INLINE void nvs_write_icfg(uint32_t val)
{
    __asm__ volatile ("icfg = %0" :: "r"(val) : "memory");
}

NVS_ALWAYS_INLINE void nvs_spi_delay(uint32_t loops)
{
    while (loops--) {
        __asm__ volatile ("nop");
    }
}

NVS_ALWAYS_INLINE void nvs_cs(int high)
{
    if (high) {
        JL_PORTD->OUT |= (1U << 0);
    } else {
        JL_PORTD->OUT &= ~(1U << 0);
    }
    nvs_spi_delay(16U);
}

NVS_ALWAYS_INLINE uint8_t nvs_spi_xfer(uint8_t byte, int receive)
{
    if (receive) {
        NVS_JL_SPI0->CON |= (1U << 12);
        NVS_JL_SPI0->BUF = 0xffU;
    } else {
        NVS_JL_SPI0->CON &= ~(1U << 12);
        NVS_JL_SPI0->BUF = byte;
    }
    nvs_csync();
    nvs_csync();
    while (!(NVS_JL_SPI0->CON & (1U << 15))) {
    }
    NVS_JL_SPI0->CON |= (1U << 14);
    return (uint8_t)(NVS_JL_SPI0->BUF & 0xffU);
}

NVS_ALWAYS_INLINE void nvs_send_cmd_addr(uint8_t cmd, uint32_t abs_addr)
{
    nvs_spi_xfer(cmd, 0);
    nvs_spi_xfer((uint8_t)(abs_addr >> 16), 0);
    nvs_spi_xfer((uint8_t)(abs_addr >> 8), 0);
    nvs_spi_xfer((uint8_t)abs_addr, 0);
}

NVS_ALWAYS_INLINE void nvs_wait_wip(void)
{
    for (;;) {
        nvs_cs(0);
        nvs_spi_xfer(0x05U, 0);
        uint8_t sr = nvs_spi_xfer(0xffU, 1);
        nvs_cs(1);
        if ((sr & 1U) == 0U) {
            break;
        }
        nvs_spi_delay(2000U);
    }
}

NVS_ALWAYS_INLINE void nvs_enter_spi0(nvs_flash_guard_t *g)
{
    g->icfg = nvs_read_icfg();
    __asm__ volatile ("cli" ::: "memory");

    while (!(NVS_CACHE_CON & (1U << 14))) {
    }
    nvs_csync();

    g->sfc_con = JL_SFC->CON;
    g->iomap0 = NVS_IOMAP_CON0;
    g->iomap1 = NVS_IOMAP_CON1;
    g->pd_dir = JL_PORTD->DIR;
    g->pd_out = JL_PORTD->OUT;

    /* Suspend SFC XIP before switching PD0..PD5 to SPI0 port A. */
    JL_SFC->CON = 0U;
    nvs_csync();

    NVS_IOMAP_CON0 &= ~(1U << 5);
    NVS_IOMAP_CON1 &= ~(1U << 1);

    JL_PORTD->DIR |= (1U << 1);
    JL_PORTD->DIR &= ~((1U << 0) | (1U << 2) | (1U << 3) | (1U << 4) | (1U << 5));
    JL_PORTD->OUT |= (1U << 0) | (1U << 2) | (1U << 3);

    NVS_JL_SPI0->CON = 0x28U;
    NVS_JL_SPI0->BAUD = 3U;
    NVS_JL_SPI0->CON |= (1U << 14) | (1U << 0);

    /* Exit continuous read (0xA0) if active from quad/dual XIP boot. */
    nvs_cs(0);
    for (int i = 0; i < 4; i++) {
        (void)nvs_spi_xfer(0xffU, 0);
    }
    nvs_cs(1);
}

NVS_ALWAYS_INLINE void nvs_exit_spi0(const nvs_flash_guard_t *g)
{
    nvs_cs(1);
    NVS_JL_SPI0->CON = 0U;

    JL_PORTD->OUT = g->pd_out;
    JL_PORTD->DIR = g->pd_dir;
    NVS_IOMAP_CON1 = g->iomap1;
    NVS_IOMAP_CON0 = g->iomap0;

    nvs_csync();
    JL_SFC->CON = g->sfc_con;
    nvs_csync();
    while (!(NVS_CACHE_CON & (1U << 14))) {
    }

    nvs_write_icfg(g->icfg);
}

static NVS_RAM_CODE void nvs_ram_read_chunk(uint32_t abs_addr, uint8_t *sram_dst, size_t len)
{
    nvs_flash_guard_t g;
    nvs_enter_spi0(&g);

    nvs_cs(0);
    nvs_send_cmd_addr(0x03U, abs_addr);
    for (size_t i = 0U; i < len; i++) {
        sram_dst[i] = nvs_spi_xfer(0xffU, 1);
    }
    nvs_cs(1);

    nvs_exit_spi0(&g);
}

static NVS_RAM_CODE void nvs_ram_read_uid(uint8_t *sram_dst, size_t len)
{
    nvs_flash_guard_t g;
    nvs_enter_spi0(&g);

    nvs_cs(0);
    nvs_spi_xfer(0x4BU, 0);
    for (int i = 0; i < 4; i++) {
        (void)nvs_spi_xfer(0x00U, 0);
    }
    for (size_t i = 0U; i < len; i++) {
        sram_dst[i] = nvs_spi_xfer(0xffU, 1);
    }
    nvs_cs(1);

    nvs_exit_spi0(&g);
}

static NVS_RAM_CODE void nvs_ram_erase_sector(uint32_t abs_addr)
{
    nvs_flash_guard_t g;
    nvs_enter_spi0(&g);

    nvs_cs(0);
    nvs_spi_xfer(0x06U, 0);
    nvs_cs(1);

    nvs_cs(0);
    nvs_send_cmd_addr(0x20U, abs_addr);
    nvs_cs(1);
    nvs_wait_wip();

    nvs_exit_spi0(&g);
}

static NVS_RAM_CODE void nvs_ram_write_page(uint32_t abs_addr, const uint8_t *sram_src, size_t len)
{
    nvs_flash_guard_t g;
    nvs_enter_spi0(&g);

    nvs_cs(0);
    nvs_spi_xfer(0x06U, 0);
    nvs_cs(1);

    nvs_cs(0);
    nvs_send_cmd_addr(0x02U, abs_addr);
    for (size_t i = 0U; i < len; i++) {
        nvs_spi_xfer(sram_src[i], 0);
    }
    nvs_cs(1);
    nvs_wait_wip();

    nvs_exit_spi0(&g);
}

static int flash_range_valid(uint32_t region_size, uint32_t offset, size_t len)
{
    if (offset > region_size) {
        return 0;
    }
    if (len > (size_t)(region_size - offset)) {
        return 0;
    }
    return 1;
}

static int norflash_lock_scheduler(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskSuspendAll();
        return 1;
    }
    return 0;
}

static void norflash_unlock_scheduler(int locked)
{
    if (locked) {
        (void)xTaskResumeAll();
    }
}

static int norflash_region_read(uint32_t base, uint32_t region_size,
                                uint32_t offset, void *buf, size_t len)
{
    if (buf == NULL || !flash_range_valid(region_size, offset, len)) {
        return -1;
    }
    int locked = norflash_lock_scheduler();
    void (* volatile fn)(uint32_t, uint8_t *, size_t) = nvs_ram_read_chunk;
    uint8_t *dst = (uint8_t *)buf;
    uint32_t abs_addr = base + offset;
    while (len > 0U) {
        size_t chunk = (len > sizeof(s_nvs_sram_buf)) ? sizeof(s_nvs_sram_buf) : len;
        fn(abs_addr, s_nvs_sram_buf, chunk);
        memcpy(dst, s_nvs_sram_buf, chunk);
        abs_addr += (uint32_t)chunk;
        dst += chunk;
        len -= chunk;
    }
    norflash_unlock_scheduler(locked);
    return 0;
}

static int norflash_region_erase_sector(uint32_t base, uint32_t region_size, uint32_t offset)
{
    uint32_t aligned = offset & ~(uint32_t)(NORFLASH_NVS_SECTOR_SIZE - 1U);
    if (!flash_range_valid(region_size, aligned, NORFLASH_NVS_SECTOR_SIZE)) {
        return -1;
    }
    int locked = norflash_lock_scheduler();
    void (* volatile fn)(uint32_t) = nvs_ram_erase_sector;
    fn(base + aligned);
    norflash_unlock_scheduler(locked);
    return 0;
}

static int norflash_region_write(uint32_t base, uint32_t region_size,
                                 uint32_t offset, const void *buf, size_t len)
{
    if (buf == NULL || !flash_range_valid(region_size, offset, len)) {
        return -1;
    }
    int locked = norflash_lock_scheduler();
    void (* volatile fn)(uint32_t, const uint8_t *, size_t) = nvs_ram_write_page;
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t abs_addr = base + offset;
    while (len > 0U) {
        size_t page_left = 256U - (size_t)(abs_addr & 255U);
        size_t chunk = (len < page_left) ? len : page_left;
        if (chunk > sizeof(s_nvs_sram_buf)) {
            chunk = sizeof(s_nvs_sram_buf);
        }
        memcpy(s_nvs_sram_buf, src, chunk);
        fn(abs_addr, s_nvs_sram_buf, chunk);
        abs_addr += (uint32_t)chunk;
        src += chunk;
        len -= chunk;
    }
    norflash_unlock_scheduler(locked);
    return 0;
}

int norflash_nvs_read(uint32_t offset, void *buf, size_t len)
{
    return norflash_region_read((uint32_t)NORFLASH_NVS_BASE, (uint32_t)NORFLASH_NVS_SIZE,
                                offset, buf, len);
}

int norflash_nvs_erase_sector(uint32_t offset)
{
    return norflash_region_erase_sector((uint32_t)NORFLASH_NVS_BASE, (uint32_t)NORFLASH_NVS_SIZE,
                                        offset);
}

int norflash_nvs_write(uint32_t offset, const void *buf, size_t len)
{
    return norflash_region_write((uint32_t)NORFLASH_NVS_BASE, (uint32_t)NORFLASH_NVS_SIZE,
                                 offset, buf, len);
}

int norflash_fs_read(uint32_t offset, void *buf, size_t len)
{
    return norflash_region_read((uint32_t)NORFLASH_FS_BASE, (uint32_t)NORFLASH_FS_SIZE,
                                offset, buf, len);
}

int norflash_fs_erase_sector(uint32_t offset)
{
    return norflash_region_erase_sector((uint32_t)NORFLASH_FS_BASE, (uint32_t)NORFLASH_FS_SIZE,
                                        offset);
}

int norflash_fs_write(uint32_t offset, const void *buf, size_t len)
{
    return norflash_region_write((uint32_t)NORFLASH_FS_BASE, (uint32_t)NORFLASH_FS_SIZE,
                                 offset, buf, len);
}

int norflash_read_reserved(uint32_t offset, void *buf, size_t len)
{
    return norflash_region_read((uint32_t)NORFLASH_RESERVED_BASE, (uint32_t)NORFLASH_RESERVED_SIZE,
                                offset, buf, len);
}

int norflash_read_uid(uint8_t uid[16])
{
    if (uid == NULL) {
        return -1;
    }
    int locked = norflash_lock_scheduler();
    void (* volatile fn)(uint8_t *, size_t) = nvs_ram_read_uid;
    fn(s_nvs_sram_buf, 16U);
    memcpy(uid, s_nvs_sram_buf, 16U);
    norflash_unlock_scheduler(locked);
    return 0;
}
