#include "board.h"
#include "usb_cdc.h"
#include "irq.h"
#include <stdarg.h>

size_t strlen(const char *s);

extern uint32_t __ram_code_lma_start;
extern uint32_t __ram_code_vma_start;
extern uint32_t __ram_code_vma_end;
extern uint32_t __data_lma_start;
extern uint32_t __data_vma_start;
extern uint32_t __data_vma_end;
extern uint32_t __bss_start;
extern uint32_t __bss_end;
extern uint32_t __sdram_bss_start;
extern uint32_t __sdram_bss_end;

static struct boot_device_info s_boot_info;
static struct flash_head s_flash_head;

__attribute__((noinline))
void board_init_memory(void)
{
    volatile uint32_t *src;
    volatile uint32_t *dst;
    volatile uint32_t *end;

    src = &__ram_code_lma_start;
    dst = &__ram_code_vma_start;
    end = &__ram_code_vma_end;
    while (dst < end) {
        *dst++ = *src++;
    }

    src = &__data_lma_start;
    dst = &__data_vma_start;
    end = &__data_vma_end;
    while (dst < end) {
        *dst++ = *src++;
    }

    dst = &__bss_start;
    end = &__bss_end;
    while (dst < end) {
        *dst++ = 0U;
    }

    dst = &__sdram_bss_start;
    end = &__sdram_bss_end;
    while (dst < end) {
        *dst++ = 0U;
    }
}

static void copy_bytes(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) {
        *d++ = *s++;
    }
}

void board_early_init(const struct boot_device_info *info)
{
    /*
     * Copy bootloader handoff metadata BEFORE irq_init() overwrites 0x01c7fe00..0x01c7ffff,
     * because BOOT_INFO_RAM (0x01c7fe08) aliases the PI32v2 vector table.
     */
    if (info != NULL) {
        copy_bytes(&s_boot_info, info, sizeof(s_boot_info));
        uintptr_t fs_addr = (uintptr_t)info->fs_info;
        if (fs_addr >= 0x01c00000UL && fs_addr + sizeof(s_flash_head) <= 0x01c80000UL) {
            copy_bytes(&s_flash_head, info->fs_info, sizeof(s_flash_head));
            s_boot_info.fs_info = &s_flash_head;
        } else {
            s_boot_info.fs_info = NULL;
        }
    }

    /* Hold PC0 high so battery-powered Xiaodu PCB boards remain latched on. */
    JL_PORTC->PD &= ~1U;
    JL_PORTC->PU |= 1U;
    JL_PORTC->HD |= 1U;
    JL_PORTC->OUT |= 1U;
    JL_PORTC->DIR &= ~1U;
    JL_PORTC->DIE |= 1U;

    /* Put UART1 in a simple enabled state (permissive in xiaodu, works as debug TX). */
    JL_UART1->CON0 = 0x0001U;
}

const struct boot_device_info *board_get_boot_info(void)
{
    return &s_boot_info;
}

void board_putc(char c)
{
    if (c == '\n') {
        JL_UART1_BUF_WORD = (uint32_t)'\r';
        usb_cdc_putc('\r');
    }
    JL_UART1_BUF_WORD = (uint32_t)(uint8_t)c;
    usb_cdc_putc(c);
}

void board_puts(const char *s)
{
    if (s == NULL) {
        return;
    }
    while (*s != '\0') {
        board_putc(*s++);
    }
}

typedef void (*fmt_emit_fn)(char c, void *ctx);

struct buf_emit_ctx {
    char  *buf;
    size_t cap;
    size_t pos;
};

static void emit_uart(char c, void *ctx)
{
    (void)ctx;
    board_putc(c);
}

static void emit_buf(char c, void *ctx)
{
    struct buf_emit_ctx *b = (struct buf_emit_ctx *)ctx;
    if (b->cap > 0U && b->pos + 1U < b->cap) {
        b->buf[b->pos] = c;
    }
    b->pos++;
}

static void fmt_uint(fmt_emit_fn emit, void *ctx, uint32_t val, uint32_t base,
                     int width, char pad, int upper, int neg)
{
    char buf[16];
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int idx = 0;

    if (val == 0U) {
        buf[idx++] = '0';
    } else {
        while (val != 0U && idx < (int)sizeof(buf)) {
            buf[idx++] = digits[val % base];
            val /= base;
        }
    }
    int total = idx + (neg ? 1 : 0);
    if (neg && pad == '0') {
        emit('-', ctx);
        neg = 0;
    }
    while (total < width) {
        emit(pad, ctx);
        total++;
    }
    if (neg) {
        emit('-', ctx);
    }
    while (idx > 0) {
        emit(buf[--idx], ctx);
    }
}

static void vformat_core(fmt_emit_fn emit, void *ctx, const char *fmt, va_list ap)
{
    if (fmt == NULL) {
        return;
    }

    while (*fmt != '\0') {
        if (*fmt != '%') {
            emit(*fmt++, ctx);
            continue;
        }
        fmt++;
        int left_align = 0;
        if (*fmt == '-') {
            left_align = 1;
            fmt++;
        }
        char pad = ' ';
        if (*fmt == '0' && !left_align) {
            pad = '0';
            fmt++;
        }
        int width = 0;
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                left_align = 1;
                width = -width;
            }
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9') {
                width = width * 10 + (*fmt - '0');
                fmt++;
            }
        }
        int prec = -1;
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            } else {
                while (*fmt >= '0' && *fmt <= '9') {
                    prec = prec * 10 + (*fmt - '0');
                    fmt++;
                }
            }
        }
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'z') {
            fmt++;
        }

        switch (*fmt) {
        case '%':
            emit('%', ctx);
            break;
        case 'c':
            emit((char)va_arg(ap, int), ctx);
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) {
                s = "(null)";
            }
            size_t len = strlen(s);
            if (prec >= 0 && (size_t)prec < len) {
                len = (size_t)prec;
            }
            if (!left_align) {
                for (int w = (int)len; w < width; w++) {
                    emit(' ', ctx);
                }
            }
            for (size_t i = 0U; i < len; i++) {
                emit(s[i], ctx);
            }
            if (left_align) {
                for (int w = (int)len; w < width; w++) {
                    emit(' ', ctx);
                }
            }
            break;
        }
        case 'd':
        case 'i': {
            int32_t v = va_arg(ap, int32_t);
            uint32_t mag = (v < 0) ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
            fmt_uint(emit, ctx, mag, 10U, width, pad, 0, v < 0);
            break;
        }
        case 'u':
            fmt_uint(emit, ctx, va_arg(ap, uint32_t), 10U, width, pad, 0, 0);
            break;
        case 'o':
            fmt_uint(emit, ctx, va_arg(ap, uint32_t), 8U, width, pad, 0, 0);
            break;
        case 'x':
            fmt_uint(emit, ctx, va_arg(ap, uint32_t), 16U, width, pad, 0, 0);
            break;
        case 'X':
            fmt_uint(emit, ctx, va_arg(ap, uint32_t), 16U, width, pad, 1, 0);
            break;
        case 'p':
            emit('0', ctx);
            emit('x', ctx);
            fmt_uint(emit, ctx, (uint32_t)(uintptr_t)va_arg(ap, void *), 16U, 8, '0', 0, 0);
            break;
        default:
            emit('%', ctx);
            if (*fmt != '\0') {
                emit(*fmt, ctx);
            }
            break;
        }
        if (*fmt != '\0') {
            fmt++;
        }
    }
}

void board_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vformat_core(emit_uart, NULL, fmt, ap);
    va_end(ap);
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct buf_emit_ctx ctx = { buf, size, 0U };
    vformat_core(emit_buf, &ctx, fmt, ap);
    if (buf != NULL && size > 0U) {
        size_t nul = (ctx.pos < size) ? ctx.pos : (size - 1U);
        buf[nul] = '\0';
    }
    return (int)ctx.pos;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, 0x7fffffffU, fmt, ap);
    va_end(ap);
    return r;
}

int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vformat_core(emit_uart, NULL, fmt, ap);
    va_end(ap);
    return 0;
}

int putchar(int c)
{
    board_putc((char)c);
    return c;
}

int puts(const char *s)
{
    board_puts(s);
    board_putc('\n');
    return 0;
}

void put_buf(const uint8_t *buf, uint32_t len)
{
    if (buf == NULL) {
        return;
    }
    for (uint32_t i = 0U; i < len; i++) {
        board_printf("%02x ", (uint32_t)buf[i]);
        if ((i & 15U) == 15U) {
            board_putc('\n');
        }
    }
    if ((len & 15U) != 0U) {
        board_putc('\n');
    }
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int is_ws(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

int sscanf(const char *str, const char *fmt, ...)
{
    va_list ap;
    const char *start = str;
    int assigned = 0;

    if (str == NULL || fmt == NULL) {
        return -1;
    }

    va_start(ap, fmt);
    while (*fmt != '\0') {
        if (is_ws(*fmt)) {
            while (is_ws(*fmt)) fmt++;
            while (is_ws(*str)) str++;
            continue;
        }
        if (*fmt != '%') {
            if (*str != *fmt) {
                break;
            }
            str++;
            fmt++;
            continue;
        }
        fmt++;
        if (*fmt == '%') {
            if (*str != '%') break;
            str++;
            fmt++;
            continue;
        }

        int suppress = 0;
        if (*fmt == '*') {
            suppress = 1;
            fmt++;
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        int is_half = 0;
        if (*fmt == 'h') {
            is_half = 1;
            fmt++;
            if (*fmt == 'h') {
                is_half = 2;
                fmt++;
            }
        } else if (*fmt == 'l') {
            fmt++;
            if (*fmt == 'l') fmt++;
        }

        char spec = *fmt++;
        if (spec == 'n') {
            if (!suppress) {
                *va_arg(ap, int *) = (int)(str - start);
            }
            continue;
        }
        if (spec == 'c') {
            int cnt = (width > 0) ? width : 1;
            char *dst = suppress ? NULL : va_arg(ap, char *);
            int i;
            for (i = 0; i < cnt && *str != '\0'; i++) {
                if (dst != NULL) dst[i] = *str;
                str++;
            }
            if (i < cnt) break;
            if (!suppress) assigned++;
            continue;
        }

        while (is_ws(*str)) str++;
        if (*str == '\0') {
            if (assigned == 0) assigned = -1;
            break;
        }

        if (spec == 's') {
            int maxw = (width > 0) ? width : 0x7fffffff;
            char *dst = suppress ? NULL : va_arg(ap, char *);
            int copied = 0;
            while (*str != '\0' && !is_ws(*str) && copied < maxw) {
                if (dst != NULL) dst[copied] = *str;
                str++;
                copied++;
            }
            if (copied == 0) break;
            if (dst != NULL) dst[copied] = '\0';
            if (!suppress) assigned++;
            continue;
        }

        int neg = 0;
        int base = 10;
        int rem = (width > 0) ? width : 0x7fffffff;
        if (spec == 'x' || spec == 'X') base = 16;
        else if (spec == 'o') base = 8;
        else if (spec == 'i') base = 0;

        if ((*str == '-' || *str == '+') && rem > 0) {
            neg = (*str == '-');
            str++;
            rem--;
        }
        if (base == 0) {
            if (rem >= 2 && str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
                base = 16; str += 2; rem -= 2;
            } else if (rem >= 1 && str[0] == '0') {
                base = 8;
            } else {
                base = 10;
            }
        } else if (base == 16 && rem >= 2 && str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
            str += 2; rem -= 2;
        }

        uint32_t acc = 0U;
        int digits = 0;
        while (rem > 0 && *str != '\0') {
            int d = hex_val(*str);
            if (d < 0 || d >= base) break;
            acc = acc * (uint32_t)base + (uint32_t)d;
            str++;
            rem--;
            digits++;
        }
        if (digits == 0) break;

        if (!suppress) {
            uint32_t outv = neg ? (uint32_t)(-(int32_t)acc) : acc;
            if (is_half == 2) *va_arg(ap, uint8_t *) = (uint8_t)outv;
            else if (is_half == 1) *va_arg(ap, uint16_t *) = (uint16_t)outv;
            else *va_arg(ap, uint32_t *) = outv;
            assigned++;
        }
    }
    va_end(ap);
    return assigned;
}

void abort(void)
{
    __asm__ volatile ("cli" ::: "memory");
    board_puts("[ABORT] abort() called\n");
    board_panic_loop();
}

void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    __asm__ volatile ("cli" ::: "memory");
    board_printf("[ASSERT] %s:%d (%s): %s\n",
                 file ? file : "?", line, func ? func : "?", expr ? expr : "?");
    board_panic_loop();
}

void board_panic_loop(void)
{
    __asm__ volatile ("cli" ::: "memory");
    xPortSchedulerStarted = 0U;
    while (1) {
        usb_cdc_poll();
    }
}

#define P33_OP_WRITE 0x00U
#define P33_OP_OR    0x20U
#define P33_OP_AND   0x40U
#define P33_OP_READ  0x80U

extern void udelay(unsigned int us);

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

static uint8_t p33_xfer(uint8_t op, uint16_t addr, uint8_t data)
{
    uint8_t ret;
    JL_P33->SPI_CON |= 1U;
    (void)p33_buf((uint8_t)(op | ((addr >> 8) & 3U)));
    (void)p33_buf((uint8_t)(addr & 0xffU));
    ret = p33_buf(data);
    JL_P33->SPI_CON &= ~1U;
    return ret;
}

static void p33_tx_1byte(uint16_t addr, uint8_t data)
{
    (void)p33_xfer(P33_OP_WRITE, addr, data);
}

static void p33_or_1byte(uint16_t addr, uint8_t data)
{
    (void)p33_xfer(P33_OP_OR, addr, data);
}

static void p33_and_1byte(uint16_t addr, uint8_t data)
{
    (void)p33_xfer(P33_OP_AND, addr, data);
}

static uint8_t p33_rx_1byte(uint16_t addr)
{
    return p33_xfer(P33_OP_READ, addr, 0x5eU);
}

void board_enable_dcdc14(void)
{
    uint8_t ana0 = p33_rx_1byte(0x00U);
    uint8_t ana5 = p33_rx_1byte(0x05U);
    uint8_t ana6 = p33_rx_1byte(0x06U);
    uint8_t ana7 = p33_rx_1byte(0x07U);
    uint8_t ana8 = p33_rx_1byte(0x08U);
    uint8_t ana9 = p33_rx_1byte(0x09U);

    if ((ana0 & 0x0cU) != 0x08U) {
        p33_or_1byte(0x00U, (uint8_t)(1U << 3));
        p33_or_1byte(0x08U, (uint8_t)(1U << 0));
        p33_tx_1byte(0x07U, (uint8_t)((ana7 & ~0x3fU) | 0x25U));
        udelay(1000U);
        p33_and_1byte(0x00U, (uint8_t)~(1U << 2));
    }

    uint8_t post_ana0 = p33_rx_1byte(0x00U);
    uint8_t post_ana7 = p33_rx_1byte(0x07U);
    uint8_t post_ana8 = p33_rx_1byte(0x08U);
    board_printf("[PWR] pre ana0=0x%02x ana5=0x%02x ana6=0x%02x ana7=0x%02x ana8=0x%02x ana9=0x%02x -> post ana0=0x%02x ana7=0x%02x ana8=0x%02x\n",
                 (uint32_t)ana0, (uint32_t)ana5, (uint32_t)ana6,
                 (uint32_t)ana7, (uint32_t)ana8, (uint32_t)ana9,
                 (uint32_t)post_ana0, (uint32_t)post_ana7, (uint32_t)post_ana8);
}

void board_reboot_to_bootloader(void)
{
    volatile char *mailbox = (volatile char *)UPDATA_BEG;
    const char *magic = UPDATA_STAY_MAGIC;

    usb_cdc_deinit();
    udelay(150000U);
    __asm__ volatile ("cli" ::: "memory");
    while (*magic != '\0') {
        *mailbox++ = *magic++;
    }
    *mailbox = '\0';

    /* Re-assert and latch PC0 power-hold in P33 before soft reset so battery stays on. */
    JL_PORTC->PD &= ~1U;
    JL_PORTC->PU |= 1U;
    JL_PORTC->HD |= 1U;
    JL_PORTC->OUT |= 1U;
    JL_PORTC->DIR &= ~1U;
    p33_or_1byte(0xd2U, 1U);
    (void)p33_rx_1byte(0xd2U);
    for (volatile uint32_t i = 0U; i < 4000U; i++) {
        __asm__ volatile ("nop");
    }

    __asm__ volatile ("csync" ::: "memory");
    JL_PWR_CON |= (1U << 4);
    while (1) {
        __asm__ volatile ("idle");
    }
}

/* Minimal freestanding C runtime helpers so we avoid libc heap/stdio collisions. */
void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0U) {
        return dst;
    }
    if (d < s) {
        while (n--) {
            *d++ = *s++;
        }
    } else {
        d += n;
        s += n;
        while (n--) {
            *--d = *--s;
        }
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n--) {
        *d++ = (uint8_t)c;
    }
    return dst;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p != '\0') {
        p++;
    }
    return (size_t)(p - s);
}

int strcmp(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    while (n > 0U && *a != '\0' && *a == *b) {
        a++;
        b++;
        n--;
    }
    if (n == 0U) {
        return 0;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb) {
            return (int)*pa - (int)*pb;
        }
        pa++;
        pb++;
    }
    return 0;
}
