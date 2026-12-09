#include "irq.h"
#include <stddef.h>

#define Q32DSP0_EMU_CON         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x0d0UL))
#define Q32DSP0_EMU_MSG         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x0d4UL))
#define Q32DSP0_ETM_CON         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1c0UL))
#define Q32DSP0_ETM_PC0         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1c4UL))
#define Q32DSP0_ETM_PC1         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1c8UL))
#define Q32DSP0_ETM_PC2         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1ccUL))
#define Q32DSP0_ETM_PC3         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1d0UL))
#define Q32DSP1_EMU_MSG         (*(volatile uint32_t *)(Q32DSP0_BASE + 0x200UL + 0x0d4UL))
#define JL_SDR_DBG_INFO         (*(volatile uint32_t *)0x00040438UL)
#define JL_DBG_CON              (*(volatile uint32_t *)0x00041c00UL)
#define COREX2_C0_CON           (*(volatile uint32_t *)0x01eee000UL)
#define COREX2_AXI_RD_INV_ID    (*(volatile uint32_t *)0x01eee370UL)
#define COREX2_AXI_WR_INV_ID    (*(volatile uint32_t *)0x01eee374UL)
#define COREX2_DBG_WR_EN        (*(volatile uint32_t *)(0x01eee000UL + 0x240UL))
#define COREX2_DBG_MSG          (*(volatile uint32_t *)(0x01eee000UL + 0x244UL))
#define COREX2_DBG_MSG_CLR      (*(volatile uint32_t *)(0x01eee000UL + 0x248UL))
#define COREX2_DBG_EN           (*(volatile uint32_t *)(0x01eee000UL + 0x340UL))
#define COREX2_DBG_CON          (*(volatile uint32_t *)(0x01eee000UL + 0x344UL))
#define COREX2_C0_WR_LIMIT_EN   (*(volatile uint32_t *)(0x01eee000UL + 0x348UL))
#define COREX2_C1_WR_LIMIT_EN   (*(volatile uint32_t *)(0x01eee000UL + 0x34cUL))
#define COREX2_PRP_WR_LIMIT_EN  (*(volatile uint32_t *)(0x01eee000UL + 0x350UL))
#define COREX2_PRP_WR_ALLOW_EN  (*(volatile uint32_t *)(0x01eee000UL + 0x354UL))
#define COREX2_PRP_OUTLIM_ERR_EN (*(volatile uint32_t *)(0x01eee000UL + 0x358UL))

extern void *const irq_stub_table[IRQ_NUM_MAX];
extern void vPortPendSVHandler(void);
extern void board_puts(const char *s);
extern void board_printf(const char *fmt, ...);
extern void board_panic_loop(void) __attribute__((noreturn));
extern void *pxCurrentTCB;
extern const char *os_current_task(void);

static void (*g_irq_handlers[IRQ_NUM_MAX])(void);
static volatile uint32_t g_irq_nesting = 0U;

volatile uint32_t __local_irq_lock_cnt = 0U;
volatile uint8_t xPortSchedulerStarted = 0U;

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

void irq_init(void)
{
    volatile uint32_t *vectors = (volatile uint32_t *)IRQ_VECTOR_TABLE_BASE;

    __asm__ volatile ("cli" ::: "memory");
    write_icfg(0x100U);

    for (uint32_t i = 0; i < 16U; i++) {
        JL_ICFG_REG(i) = 0U;
    }
    JL_ILAT_CLR = 0xffU;
    JL_IPMASK = 0U;

    for (uint32_t i = 0; i < IRQ_NUM_MAX; i++) {
        g_irq_handlers[i] = NULL;
        vectors[i] = (uint32_t)(uintptr_t)irq_stub_table[i];
    }

    /* Dedicate software IRQ 120 directly to the FreeRTOS context switcher. */
    vectors[IRQ_SOFT0_IDX] = (uint32_t)(uintptr_t)vPortPendSVHandler;
    JL_ICFG_REG(IRQ_SOFT0_IDX >> 3) =
        (JL_ICFG_REG(IRQ_SOFT0_IDX >> 3) & ~0x0fU) | 0x01U; /* IE=1, priority=0 */

    /* Clear stale MaskROM/bootloader debug traps (matching SDK debug_clear/debug_init). */
    if ((COREX2_DBG_WR_EN & 1U) == 0U) {
        COREX2_DBG_WR_EN = 0xe7U;
    }
    JL_SDR_DBG_INFO = 0U;
    JL_DBG_CON = 0U;
    COREX2_DBG_CON = 0U;
    COREX2_DBG_EN = 0U;
    COREX2_C0_WR_LIMIT_EN = 0U;
    COREX2_C1_WR_LIMIT_EN = 0U;
    COREX2_PRP_WR_LIMIT_EN = 0U;
    COREX2_PRP_WR_ALLOW_EN = 0U;
    COREX2_PRP_OUTLIM_ERR_EN = 0U;
    COREX2_DBG_MSG_CLR = 0xffffffffU;
    if ((COREX2_DBG_WR_EN & 1U) != 0U) {
        COREX2_DBG_WR_EN = 0xe7U;
    }

    Q32DSP0_EMU_CON = 0U;
    Q32DSP0_EMU_MSG = 0xffffffffU;
    Q32DSP1_EMU_MSG = 0xffffffffU;
    Q32DSP0_EMU_CON = (1U << 2) | (1U << 8); /* div0_err | etm_wp0_err; keep BIT(0) misalign_err disabled */
    Q32DSP0_ETM_CON |= 1U;
}

void request_irq(uint8_t index, uint8_t priority, void (*handler)(void), uint8_t cpu_id)
{
    (void)cpu_id;
    if (index >= IRQ_NUM_MAX) {
        return;
    }

    volatile uint32_t *vectors = (volatile uint32_t *)IRQ_VECTOR_TABLE_BASE;
    uint32_t word = (uint32_t)index >> 3;
    uint32_t shift = ((uint32_t)index & 7U) * 4U;
    uint32_t cfg = (((uint32_t)priority & 7U) << 1) | 1U;
    uint16_t first_hw = (handler != NULL) ? *(const uint16_t *)(uintptr_t)handler : 0U;

    __local_irq_disable();
    if (handler != NULL && (first_hw == 0x04e9U || first_hw == 0x04e1U)) {
        /* Handler uses __attribute__((interrupt(""))) ([--sp]={psr,[rets,]reti} ... rti). */
        g_irq_handlers[index] = NULL;
        vectors[index] = (uint32_t)(uintptr_t)handler;
    } else {
        g_irq_handlers[index] = handler;
        vectors[index] = (uint32_t)(uintptr_t)irq_stub_table[index];
    }
    JL_ICFG_REG(word) = (JL_ICFG_REG(word) & ~(0x0fU << shift)) | (cfg << shift);
    __local_irq_enable();
}

void unrequest_irq(uint8_t index, uint8_t cpu_id)
{
    (void)cpu_id;
    if (index >= IRQ_NUM_MAX) {
        return;
    }

    volatile uint32_t *vectors = (volatile uint32_t *)IRQ_VECTOR_TABLE_BASE;

    __local_irq_disable();
    bit_clr_ie(index);
    g_irq_handlers[index] = NULL;
    vectors[index] = (uint32_t)(uintptr_t)irq_stub_table[index];
    __local_irq_enable();
}

void bit_set_ie(uint8_t index)
{
    if (index >= IRQ_NUM_MAX) {
        return;
    }
    uint32_t word = (uint32_t)index >> 3;
    uint32_t shift = ((uint32_t)index & 7U) * 4U;
    JL_ICFG_REG(word) |= (1U << shift);
}

void bit_clr_ie(uint8_t index)
{
    if (index >= IRQ_NUM_MAX) {
        return;
    }
    uint32_t word = (uint32_t)index >> 3;
    uint32_t shift = ((uint32_t)index & 7U) * 4U;
    JL_ICFG_REG(word) &= ~(1U << shift);
}

int irq_read(uint32_t index)
{
    if (index >= IRQ_NUM_MAX) {
        return 0;
    }
    uint32_t word = index >> 5;
    uint32_t bit = index & 31U;
    return (int)((JL_IPND_REG(word) >> bit) & 1U);
}

int cpu_in_irq(void)
{
    return (g_irq_nesting != 0U) || ((read_icfg() & 0xffU) != 0U);
}

int cpu_irq_disabled(void)
{
    return (read_icfg() & 0x300U) != 0x300U;
}

void __local_irq_disable(void)
{
    __asm__ volatile ("cli" ::: "memory");
    if (!cpu_in_irq()) {
        __local_irq_lock_cnt++;
    }
}

void __local_irq_enable(void)
{
    if (cpu_in_irq()) {
        return;
    }
    if (__local_irq_lock_cnt > 0U) {
        __local_irq_lock_cnt--;
    }
    if (__local_irq_lock_cnt == 0U && xPortSchedulerStarted) {
        __asm__ volatile ("sti" ::: "memory");
    }
}

void local_irq_disable(void)
{
    __local_irq_disable();
}

void local_irq_enable(void)
{
    __local_irq_enable();
}

void sys_local_irq_disable(void)
{
    __local_irq_disable();
}

void sys_local_irq_enable(void)
{
    __local_irq_enable();
}

uint32_t ulPortSetInterruptMaskFromISR(void)
{
    uint32_t saved = read_icfg();
    __asm__ volatile ("cli" ::: "memory");
    return saved;
}

void vPortClearInterruptMaskFromISR(uint32_t ulSavedIcfg)
{
    write_icfg(ulSavedIcfg);
}

void vPortIrqDispatch(uint32_t irq_num, const uint32_t *frame)
{
    g_irq_nesting++;
    if (irq_num < IRQ_NUM_MAX && g_irq_handlers[irq_num] != NULL) {
        g_irq_handlers[irq_num]();
    } else {
        uint32_t r_usp = 0U, r_ssp = 0U, r_icfg = 0U;
        uint32_t emu_con = Q32DSP0_EMU_CON;
        uint32_t emu_msg = Q32DSP0_EMU_MSG;
        uint32_t dbg_en  = COREX2_DBG_EN;
        uint32_t dbg_msg = COREX2_DBG_MSG;
        uint32_t dbg_con = COREX2_DBG_CON;
        uint32_t etm3 = Q32DSP0_ETM_PC3;
        uint32_t etm2 = Q32DSP0_ETM_PC2;
        uint32_t etm1 = Q32DSP0_ETM_PC1;
        uint32_t etm0 = Q32DSP0_ETM_PC0;
        const char *task_name = (pxCurrentTCB != NULL) ? os_current_task() : "(none)";

        __asm__ volatile ("%0 = usp" : "=r"(r_usp));
        __asm__ volatile ("%0 = ssp" : "=r"(r_ssp));
        __asm__ volatile ("%0 = icfg" : "=r"(r_icfg));

        board_printf("[IRQ/EX] unhandled irq=%u task=%s tcb=0x%08x\n",
                     irq_num,
                     task_name != NULL ? task_name : "(null)",
                     (uint32_t)(uintptr_t)pxCurrentTCB);
        board_printf("[IRQ/EX] reti=0x%08x rets=0x%08x psr=0x%08x usp=0x%08x ssp=0x%08x icfg=0x%08x\n",
                     frame[0], frame[1], frame[2], r_usp, r_ssp, r_icfg);
        board_printf("[IRQ/EX] emu_con=0x%08x emu_msg=0x%08x dbg_en=0x%08x dbg_msg=0x%08x dbg_con=0x%08x\n",
                     emu_con, emu_msg, dbg_en, dbg_msg, dbg_con);
        board_printf("[IRQ/EX] ipnd0=0x%08x ipnd1=0x%08x sdr_dbg=0x%08x axi_dbg=0x%08x c0_con=0x%08x emu1=0x%08x\n",
                     JL_IPND_REG(0), JL_IPND_REG(1), JL_SDR_DBG_INFO, JL_DBG_CON,
                     COREX2_C0_CON, Q32DSP1_EMU_MSG);
        board_printf("[IRQ/EX] etm=0x%08x->0x%08x->0x%08x->0x%08x\n",
                     etm3, etm2, etm1, etm0);
        board_printf("[IRQ/EX] r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x\n",
                     frame[18], frame[3], frame[4], frame[5],
                     frame[6], frame[7], frame[8], frame[9]);
        board_printf("[IRQ/EX] r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x r13=%08x r14=%08x r15=%08x\n",
                     frame[10], frame[11], frame[12], frame[13],
                     frame[14], frame[15], frame[16], frame[17]);
        board_panic_loop();
    }
    g_irq_nesting--;
}
