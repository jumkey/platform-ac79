#ifndef PI32V2_IRQ_H
#define PI32V2_IRQ_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Core 0 q32DSP(0) interrupt controller and tick timer registers. */
#define Q32DSP0_BASE            0x01eef000UL

#define JL_TTMR_CON             (*(volatile uint8_t *)(Q32DSP0_BASE + 0x0ecUL))
#define JL_TTMR_CNT             (*(volatile uint32_t *)(Q32DSP0_BASE + 0x0f0UL))
#define JL_TTMR_PRD             (*(volatile uint32_t *)(Q32DSP0_BASE + 0x0f4UL))

#define JL_ICFG_REG(n)          (*(volatile uint32_t *)(Q32DSP0_BASE + 0x100UL + ((uint32_t)(n) * 4UL)))
#define JL_IPND_REG(n)          (*(volatile uint32_t *)(Q32DSP0_BASE + 0x180UL + ((uint32_t)(n) * 4UL)))
#define JL_ILAT_SET             (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1a0UL))
#define JL_ILAT_CLR             (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1a4UL))
#define JL_IPMASK               (*(volatile uint32_t *)(Q32DSP0_BASE + 0x1a8UL))

#define IRQ_VECTOR_TABLE_BASE   0x01c7fe00UL
#define IRQ_NUM_MAX             128U

/* Hardware IRQ numbers used in Phase 2. */
#define IRQ_TICK_TMR_IDX        3U
#define IRQ_TIMER0_IDX          4U
#define IRQ_TIMER1_IDX          5U
#define IRQ_TIMER2_IDX          6U
#define IRQ_USB_SOF_IDX         8U
#define IRQ_USB_CTRL_IDX        9U
#define IRQ_AUDIO_IDX           13U
#define IRQ_UART1_IDX           20U
#define IRQ_UART2_IDX           21U
#define IRQ_WIFI_IDX            52U
#define IRQ_SARADC_IDX          24U
#define IRQ_SOFT0_IDX           120U

void irq_init(void);
void request_irq(uint8_t index, uint8_t priority, void (*handler)(void), uint8_t cpu_id);
void unrequest_irq(uint8_t index, uint8_t cpu_id);
void bit_set_ie(uint8_t index);
void bit_clr_ie(uint8_t index);
int irq_read(uint32_t index);
int cpu_in_irq(void);
int cpu_irq_disabled(void);

void __local_irq_disable(void);
void __local_irq_enable(void);
void local_irq_disable(void);
void local_irq_enable(void);
void sys_local_irq_disable(void);
void sys_local_irq_enable(void);

extern volatile uint32_t __local_irq_lock_cnt;
extern volatile uint8_t xPortSchedulerStarted;

#ifdef __cplusplus
}
#endif

#endif /* PI32V2_IRQ_H */
