#include "osal.h"
#include "FreeRTOS.h"
#include "task.h"

#include <string.h>

#define OSAL_ALLOC_MAGIC 0x41433739U

uint8_t ucHeap[configTOTAL_HEAP_SIZE] __attribute__((section(".sdram_bss"), aligned(8)));

typedef struct __attribute__((aligned(8))) {
    u32 magic;
    u32 size;
} osal_alloc_hdr_t;

void *malloc(size_t size)
{
    size_t req = (size == 0U) ? 1U : size;
    osal_alloc_hdr_t *hdr = (osal_alloc_hdr_t *)pvPortMalloc(sizeof(osal_alloc_hdr_t) + req);
    if (hdr == NULL) {
        return NULL;
    }
    hdr->magic = OSAL_ALLOC_MAGIC;
    hdr->size = (u32)req;
    return (void *)(hdr + 1);
}

void free(void *ptr)
{
    if (ptr == NULL) {
        return;
    }
    osal_alloc_hdr_t *hdr = ((osal_alloc_hdr_t *)ptr) - 1;
    if (hdr->magic == OSAL_ALLOC_MAGIC) {
        hdr->magic = 0U;
        vPortFree(hdr);
    }
}

void *zalloc(size_t size)
{
    void *p = malloc(size);
    if (p != NULL) {
        memset(p, 0, size);
    }
    return p;
}

void *calloc(size_t count, size_t size)
{
    if (count != 0U && size > ((size_t)-1) / count) {
        return NULL;
    }
    return zalloc(count * size);
}

void *realloc(void *ptr, size_t size)
{
    if (ptr == NULL) {
        return malloc(size);
    }
    if (size == 0U) {
        free(ptr);
        return NULL;
    }

    osal_alloc_hdr_t *hdr = ((osal_alloc_hdr_t *)ptr) - 1;
    if (hdr->magic != OSAL_ALLOC_MAGIC) {
        return NULL;
    }

    void *next = malloc(size);
    if (next == NULL) {
        return NULL;
    }
    size_t copy = (hdr->size < size) ? hdr->size : size;
    memcpy(next, ptr, copy);
    free(ptr);
    return next;
}

void *ram_malloc(size_t size)
{
    return malloc(size);
}

void ram_free(void *ptr)
{
    free(ptr);
}

void *vmalloc(unsigned long size)
{
    return malloc((size_t)size);
}

void kfree(const void *ptr)
{
    free((void *)ptr);
}

void *kzalloc(unsigned int size, int flags)
{
    (void)flags;
    return zalloc((size_t)size);
}

size_t xPortGetPhysiceMemorySize(void)
{
    return xPortGetFreeHeapSize();
}

/*------------------- Circular Buffer -------------------*/

void cbuf_init(cbuffer_t *cbuf, void *buf, u32 size)
{
    if (cbuf == NULL || buf == NULL || size == 0U) {
        return;
    }
    cbuf->begin = (u8 *)buf;
    cbuf->end = (u8 *)buf + size;
    cbuf->read_ptr = cbuf->begin;
    cbuf->write_ptr = cbuf->begin;
    cbuf->tmp_ptr = cbuf->begin;
    cbuf->tmp_len = 0U;
    cbuf->data_len = 0U;
    cbuf->total_len = size;
}

void cbuf_clear(cbuffer_t *cbuf)
{
    if (cbuf == NULL) {
        return;
    }
    taskENTER_CRITICAL();
    cbuf->read_ptr = cbuf->begin;
    cbuf->write_ptr = cbuf->begin;
    cbuf->tmp_ptr = cbuf->begin;
    cbuf->tmp_len = 0U;
    cbuf->data_len = 0U;
    taskEXIT_CRITICAL();
}

u32 cbuf_get_data_size(cbuffer_t *cbuf)
{
    return (cbuf != NULL) ? cbuf->data_len : 0U;
}

u32 cbuf_write(cbuffer_t *cbuf, void *buf, u32 len)
{
    if (cbuf == NULL || buf == NULL || len == 0U) {
        return 0U;
    }

    taskENTER_CRITICAL();
    u32 free_len = cbuf->total_len - cbuf->data_len;
    u32 wr = (len > free_len) ? free_len : len;
    u32 first = (u32)(cbuf->end - cbuf->write_ptr);
    if (first > wr) {
        first = wr;
    }
    memcpy(cbuf->write_ptr, buf, first);
    if (wr > first) {
        memcpy(cbuf->begin, (const u8 *)buf + first, wr - first);
        cbuf->write_ptr = cbuf->begin + (wr - first);
    } else {
        cbuf->write_ptr += first;
        if (cbuf->write_ptr >= cbuf->end) {
            cbuf->write_ptr = cbuf->begin;
        }
    }
    cbuf->data_len += wr;
    taskEXIT_CRITICAL();

    return wr;
}

u32 cbuf_read(cbuffer_t *cbuf, void *buf, u32 len)
{
    if (cbuf == NULL || buf == NULL || len == 0U) {
        return 0U;
    }

    taskENTER_CRITICAL();
    u32 rd = (len > cbuf->data_len) ? cbuf->data_len : len;
    u32 first = (u32)(cbuf->end - cbuf->read_ptr);
    if (first > rd) {
        first = rd;
    }
    memcpy(buf, cbuf->read_ptr, first);
    if (rd > first) {
        memcpy((u8 *)buf + first, cbuf->begin, rd - first);
        cbuf->read_ptr = cbuf->begin + (rd - first);
    } else {
        cbuf->read_ptr += first;
        if (cbuf->read_ptr >= cbuf->end) {
            cbuf->read_ptr = cbuf->begin;
        }
    }
    cbuf->data_len -= rd;
    taskEXIT_CRITICAL();

    return rd;
}

void *cbuf_read_alloc(cbuffer_t *cbuf, u32 *len)
{
    if (cbuf == NULL || len == NULL) {
        return NULL;
    }
    taskENTER_CRITICAL();
    u32 avail = cbuf->data_len;
    u32 tail = (u32)(cbuf->end - cbuf->read_ptr);
    u32 contig = (avail < tail) ? avail : tail;
    *len = contig;
    void *ptr = (contig > 0U) ? (void *)cbuf->read_ptr : NULL;
    taskEXIT_CRITICAL();
    return ptr;
}

void cbuf_read_updata(cbuffer_t *cbuf, u32 len)
{
    if (cbuf == NULL || len == 0U) {
        return;
    }
    taskENTER_CRITICAL();
    u32 adv = (len > cbuf->data_len) ? cbuf->data_len : len;
    cbuf->read_ptr += adv;
    if (cbuf->read_ptr >= cbuf->end) {
        cbuf->read_ptr = cbuf->begin + (cbuf->read_ptr - cbuf->end);
    }
    cbuf->data_len -= adv;
    taskEXIT_CRITICAL();
}

void *cbuf_write_alloc(cbuffer_t *cbuf, u32 *len)
{
    if (cbuf == NULL || len == NULL) {
        return NULL;
    }
    taskENTER_CRITICAL();
    u32 free_len = cbuf->total_len - cbuf->data_len;
    u32 tail = (u32)(cbuf->end - cbuf->write_ptr);
    u32 contig = (free_len < tail) ? free_len : tail;
    *len = contig;
    void *ptr = (contig > 0U) ? (void *)cbuf->write_ptr : NULL;
    taskEXIT_CRITICAL();
    return ptr;
}

void cbuf_write_updata(cbuffer_t *cbuf, u32 len)
{
    if (cbuf == NULL || len == 0U) {
        return;
    }
    taskENTER_CRITICAL();
    u32 free_len = cbuf->total_len - cbuf->data_len;
    u32 adv = (len > free_len) ? free_len : len;
    cbuf->write_ptr += adv;
    if (cbuf->write_ptr >= cbuf->end) {
        cbuf->write_ptr = cbuf->begin + (cbuf->write_ptr - cbuf->end);
    }
    cbuf->data_len += adv;
    taskEXIT_CRITICAL();
}
