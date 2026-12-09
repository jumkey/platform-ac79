#include "osal.h"
#include "irq.h"
#include <stddef.h>
#include <stdint.h>

#define WL82_RAND_R64L (*(volatile uint32_t *)0x13b00UL)
#define WL82_RAND_R64H (*(volatile uint32_t *)0x13b04UL)

void *mbedtls_port_calloc(size_t nmemb, size_t size)
{
    if (nmemb == 0U || size == 0U) {
        return zalloc(1U);
    }
    if (size > ((size_t)-1) / nmemb) {
        return NULL;
    }
    return zalloc(nmemb * size);
}

void mbedtls_port_free(void *ptr)
{
    if (ptr != NULL) {
        free(ptr);
    }
}

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    if (output == NULL || olen == NULL) {
        return -1;
    }
    size_t pos = 0U;
    while (pos < len) {
        uint32_t rnd = WL82_RAND_R64L ^ WL82_RAND_R64H ^ JL_TTMR_CNT ^ (uint32_t)sys_timer_get_ms();
        /* Small spin mix between consecutive reads so R64L advances. */
        for (volatile int i = 0; i < 8; i++) {
            __asm__ volatile ("nop");
        }
        rnd ^= (WL82_RAND_R64L << 13) | (WL82_RAND_R64L >> 19);
        for (size_t b = 0U; b < 4U && pos < len; b++) {
            output[pos++] = (unsigned char)((rnd >> (b * 8U)) & 0xffU);
        }
    }
    *olen = len;
    return 0;
}

void ac79_random_bytes(uint8_t *out, size_t len)
{
    size_t olen = 0U;
    (void)mbedtls_hardware_poll(NULL, out, len, &olen);
}
