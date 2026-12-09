#include "osal.h"
#include "irq.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * Open-source replacement for JieLi lbuf (variable-length pooled packet buffer
 * with reference counting and channel push/pop) required by btctrler.a.
 */

struct lbuf_list_head {
    struct lbuf_list_head *next;
    struct lbuf_list_head *prev;
};

struct lbuff_head {
    int magic_a;
    struct lbuf_list_head head;
    struct lbuf_list_head free;
    uint32_t lock;
    uint8_t align;
    uint16_t priv_len;
    uint32_t total_size;
    uint32_t last_addr;
    void *priv;
    int magic_b;
};

struct lbuff_state {
    uint32_t avaliable;
    uint32_t fragment;
    uint32_t max_continue_len;
    int num;
};

#define LBUF_HEAD_MAGIC 0x4C425546
#define LBUF_BLK_MAGIC  0x5A3CU

struct lbuf_block {
    uint16_t magic;
    uint8_t  in_use;
    uint8_t  ref;
    uint8_t  chan_mask;
    uint8_t  pad[3];
    uint32_t size;       /* Payload capacity in bytes (excludes header) */
    struct lbuff_head *pool;
    struct lbuf_block *next_phys;
    struct lbuf_block *prev_phys;
    struct lbuf_block *next_q;
};

static inline uint32_t align_up(uint32_t v, uint32_t a)
{
    if (a <= 1U) {
        return v;
    }
    return (v + (a - 1U)) & ~(a - 1U);
}

static inline uint32_t irq_save_lock(void)
{
    uint32_t saved = cpu_irq_disabled();
    local_irq_disable();
    return saved;
}

static inline void irq_restore_lock(uint32_t saved)
{
    if (!saved) {
        local_irq_enable();
    }
}

struct lbuff_head *lbuf_init(void *buf, uint32_t len, int align, int priv_head_len)
{
    if (buf == NULL || len <= sizeof(struct lbuff_head) + sizeof(struct lbuf_block) + 16U) {
        return NULL;
    }

    uint32_t a = (align >= 4) ? (uint32_t)align : 4U;
    uintptr_t base = (uintptr_t)buf;
    uintptr_t aligned_base = (base + 3U) & ~(uintptr_t)3U;
    uint32_t lost = (uint32_t)(aligned_base - base);
    if (len <= lost + sizeof(struct lbuff_head) + sizeof(struct lbuf_block) + 16U) {
        return NULL;
    }

    struct lbuff_head *head = (struct lbuff_head *)aligned_base;
    memset(head, 0, sizeof(*head));
    head->magic_a = LBUF_HEAD_MAGIC;
    head->magic_b = LBUF_HEAD_MAGIC;
    head->align = (uint8_t)a;
    head->priv_len = (uint16_t)((priv_head_len > 0) ? priv_head_len : 0);
    head->total_size = len - lost;

    uintptr_t first_addr = align_up((uint32_t)(aligned_base + sizeof(struct lbuff_head)), 4U);
    uint32_t avail_total = (uint32_t)((aligned_base + head->total_size) - first_addr);
    if (avail_total <= sizeof(struct lbuf_block)) {
        return NULL;
    }

    struct lbuf_block *first = (struct lbuf_block *)first_addr;
    first->magic = LBUF_BLK_MAGIC;
    first->in_use = 0U;
    first->ref = 0U;
    first->chan_mask = 0U;
    first->size = avail_total - (uint32_t)sizeof(struct lbuf_block);
    first->pool = head;
    first->next_phys = NULL;
    first->prev_phys = NULL;
    first->next_q = NULL;

    head->priv = first; /* Head of physical block chain */
    head->last_addr = 0U; /* Head of pushed FIFO queue */
    return head;
}

void *lbuf_alloc(struct lbuff_head *head, uint32_t len)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC || len == 0U) {
        return NULL;
    }

    uint32_t a = (head->align >= 4U) ? (uint32_t)head->align : 4U;
    uint32_t need = align_up(len, a);
    uint32_t saved = irq_save_lock();

    struct lbuf_block *blk = (struct lbuf_block *)head->priv;
    while (blk != NULL) {
        if (!blk->in_use && blk->size >= need) {
            uint32_t remain = blk->size - need;
            if (remain >= (uint32_t)sizeof(struct lbuf_block) + a) {
                uintptr_t next_addr = (uintptr_t)(blk + 1) + need;
                struct lbuf_block *nb = (struct lbuf_block *)next_addr;
                nb->magic = LBUF_BLK_MAGIC;
                nb->in_use = 0U;
                nb->ref = 0U;
                nb->chan_mask = 0U;
                nb->size = remain - (uint32_t)sizeof(struct lbuf_block);
                nb->pool = head;
                nb->next_phys = blk->next_phys;
                nb->prev_phys = blk;
                nb->next_q = NULL;
                if (blk->next_phys != NULL) {
                    blk->next_phys->prev_phys = nb;
                }
                blk->next_phys = nb;
                blk->size = need;
            }
            blk->in_use = 1U;
            blk->ref = 1U;
            blk->chan_mask = 0U;
            blk->next_q = NULL;
            irq_restore_lock(saved);
            return (void *)(blk + 1);
        }
        blk = blk->next_phys;
    }

    irq_restore_lock(saved);
    return NULL;
}

void *lbuf_realloc(void *lbuf, int size)
{
    if (lbuf == NULL || size <= 0) {
        return NULL;
    }
    struct lbuf_block *blk = ((struct lbuf_block *)lbuf) - 1;
    if (blk->magic != LBUF_BLK_MAGIC || !blk->in_use || blk->pool == NULL) {
        return NULL;
    }

    uint32_t a = (blk->pool->align >= 4U) ? (uint32_t)blk->pool->align : 4U;
    uint32_t need = align_up((uint32_t)size, a);
    if (need > blk->size) {
        return NULL;
    }

    uint32_t saved = irq_save_lock();
    uint32_t remain = blk->size - need;
    if (remain >= (uint32_t)sizeof(struct lbuf_block) + a) {
        uintptr_t next_addr = (uintptr_t)(blk + 1) + need;
        struct lbuf_block *nb = (struct lbuf_block *)next_addr;
        nb->magic = LBUF_BLK_MAGIC;
        nb->in_use = 0U;
        nb->ref = 0U;
        nb->chan_mask = 0U;
        nb->size = remain - (uint32_t)sizeof(struct lbuf_block);
        nb->pool = blk->pool;
        nb->next_phys = blk->next_phys;
        nb->prev_phys = blk;
        nb->next_q = NULL;
        if (blk->next_phys != NULL) {
            blk->next_phys->prev_phys = nb;
        }
        blk->next_phys = nb;
        blk->size = need;

        /* Coalesce newly freed tail with following free block. */
        if (nb->next_phys != NULL && !nb->next_phys->in_use) {
            struct lbuf_block *after = nb->next_phys;
            nb->size += (uint32_t)sizeof(struct lbuf_block) + after->size;
            nb->next_phys = after->next_phys;
            if (after->next_phys != NULL) {
                after->next_phys->prev_phys = nb;
            }
        }
    }
    irq_restore_lock(saved);
    return lbuf;
}

int lbuf_empty(struct lbuff_head *head)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC) {
        return 1;
    }
    return (head->last_addr == 0U) ? 1 : 0;
}

void lbuf_clear(struct lbuff_head *head)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC) {
        return;
    }
    uint32_t saved = irq_save_lock();
    struct lbuf_block *first = (struct lbuf_block *)head->priv;
    if (first != NULL) {
        uint32_t avail_total = (uint32_t)(((uintptr_t)head + head->total_size) - (uintptr_t)first);
        first->magic = LBUF_BLK_MAGIC;
        first->in_use = 0U;
        first->ref = 0U;
        first->chan_mask = 0U;
        first->size = avail_total - (uint32_t)sizeof(struct lbuf_block);
        first->next_phys = NULL;
        first->prev_phys = NULL;
        first->next_q = NULL;
    }
    head->last_addr = 0U;
    irq_restore_lock(saved);
}

void lbuf_push(void *lbuf, uint8_t channel_map)
{
    if (lbuf == NULL) {
        return;
    }
    struct lbuf_block *blk = ((struct lbuf_block *)lbuf) - 1;
    if (blk->magic != LBUF_BLK_MAGIC || !blk->in_use || blk->pool == NULL) {
        return;
    }

    uint32_t saved = irq_save_lock();
    blk->chan_mask = channel_map;
    blk->next_q = NULL;
    struct lbuf_block *q = (struct lbuf_block *)(uintptr_t)blk->pool->last_addr;
    if (q == NULL) {
        blk->pool->last_addr = (uint32_t)(uintptr_t)blk;
    } else {
        while (q->next_q != NULL) {
            q = q->next_q;
        }
        q->next_q = blk;
    }
    irq_restore_lock(saved);
}

void *lbuf_pop(struct lbuff_head *head, uint8_t channel)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC) {
        return NULL;
    }
    uint32_t saved = irq_save_lock();
    struct lbuf_block *prev = NULL;
    struct lbuf_block *cur = (struct lbuf_block *)(uintptr_t)head->last_addr;
    while (cur != NULL) {
        if (cur->chan_mask & channel) {
            cur->chan_mask &= (uint8_t)~channel;
            if (cur->chan_mask == 0U) {
                if (prev == NULL) {
                    head->last_addr = (uint32_t)(uintptr_t)cur->next_q;
                } else {
                    prev->next_q = cur->next_q;
                }
                cur->next_q = NULL;
            }
            irq_restore_lock(saved);
            return (void *)(cur + 1);
        }
        prev = cur;
        cur = cur->next_q;
    }
    irq_restore_lock(saved);
    return NULL;
}

void lbuf_inc_ref(void *lbuf)
{
    if (lbuf == NULL) {
        return;
    }
    struct lbuf_block *blk = ((struct lbuf_block *)lbuf) - 1;
    if (blk->magic != LBUF_BLK_MAGIC || !blk->in_use) {
        return;
    }
    uint32_t saved = irq_save_lock();
    if (blk->ref < 255U) {
        blk->ref++;
    }
    irq_restore_lock(saved);
}

int lbuf_free(void *lbuf)
{
    if (lbuf == NULL) {
        return 0;
    }
    struct lbuf_block *blk = ((struct lbuf_block *)lbuf) - 1;
    if (blk->magic != LBUF_BLK_MAGIC || !blk->in_use) {
        return 0;
    }

    uint32_t saved = irq_save_lock();
    if (blk->ref > 1U) {
        blk->ref--;
        irq_restore_lock(saved);
        return 0;
    }

    blk->ref = 0U;
    blk->in_use = 0U;
    blk->chan_mask = 0U;

    /* Coalesce with next physical free block. */
    if (blk->next_phys != NULL && !blk->next_phys->in_use) {
        struct lbuf_block *after = blk->next_phys;
        blk->size += (uint32_t)sizeof(struct lbuf_block) + after->size;
        blk->next_phys = after->next_phys;
        if (after->next_phys != NULL) {
            after->next_phys->prev_phys = blk;
        }
    }
    /* Coalesce with previous physical free block. */
    if (blk->prev_phys != NULL && !blk->prev_phys->in_use) {
        struct lbuf_block *before = blk->prev_phys;
        before->size += (uint32_t)sizeof(struct lbuf_block) + blk->size;
        before->next_phys = blk->next_phys;
        if (blk->next_phys != NULL) {
            blk->next_phys->prev_phys = before;
        }
    }

    irq_restore_lock(saved);
    return 1;
}

void lbuf_free_check(void *lbuf, uint32_t rets)
{
    (void)lbuf;
    (void)rets;
}

uint32_t lbuf_free_space(struct lbuff_head *head)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC) {
        return 0U;
    }
    uint32_t saved = irq_save_lock();
    uint32_t max_blk = 0U;
    struct lbuf_block *blk = (struct lbuf_block *)head->priv;
    while (blk != NULL) {
        if (!blk->in_use && blk->size > max_blk) {
            max_blk = blk->size;
        }
        blk = blk->next_phys;
    }
    irq_restore_lock(saved);
    return max_blk;
}

int lbuf_remain_space(struct lbuff_head *head)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC) {
        return 0;
    }
    uint32_t saved = irq_save_lock();
    uint32_t total = 0U;
    struct lbuf_block *blk = (struct lbuf_block *)head->priv;
    while (blk != NULL) {
        if (!blk->in_use) {
            total += blk->size;
        }
        blk = blk->next_phys;
    }
    irq_restore_lock(saved);
    return (int)total;
}

void lbuf_state(struct lbuff_head *head, struct lbuff_state *state)
{
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC) {
        return;
    }
    uint32_t saved = irq_save_lock();
    struct lbuf_block *blk = (struct lbuf_block *)head->priv;
    while (blk != NULL) {
        if (!blk->in_use) {
            state->avaliable += blk->size;
            state->fragment++;
            state->num++;
            if (blk->size > state->max_continue_len) {
                state->max_continue_len = blk->size;
            }
        }
        blk = blk->next_phys;
    }
    irq_restore_lock(saved);
}

void lbuf_dump(struct lbuff_head *head)
{
    struct lbuff_state st;
    lbuf_state(head, &st);
    printf("[LBUF] avail=%u max=%u frags=%u\n",
           (unsigned)st.avaliable, (unsigned)st.max_continue_len, (unsigned)st.fragment);
}

int lbuf_avaliable(struct lbuff_head *head, int size)
{
    if (head == NULL || head->magic_a != LBUF_HEAD_MAGIC || size <= 0) {
        return 0;
    }
    uint32_t a = (head->align >= 4U) ? (uint32_t)head->align : 4U;
    uint32_t unit = align_up((uint32_t)size, a) + (uint32_t)sizeof(struct lbuf_block);
    uint32_t saved = irq_save_lock();
    int cnt = 0;
    struct lbuf_block *blk = (struct lbuf_block *)head->priv;
    while (blk != NULL) {
        if (!blk->in_use && blk->size >= (uint32_t)size) {
            cnt += (int)((blk->size + (uint32_t)sizeof(struct lbuf_block)) / unit);
        }
        blk = blk->next_phys;
    }
    irq_restore_lock(saved);
    return cnt;
}

int lbuf_real_size(void *lbuf)
{
    if (lbuf == NULL) {
        return 0;
    }
    struct lbuf_block *blk = ((struct lbuf_block *)lbuf) - 1;
    if (blk->magic != LBUF_BLK_MAGIC) {
        return 0;
    }
    return (int)blk->size;
}
