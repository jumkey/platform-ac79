#include "FreeRTOS.h"
#include "task.h"
#include "irq.h"

extern void vPortStartFirstTask(void);
extern void board_puts(const char *s);
extern void board_panic_loop(void) __attribute__((noreturn));

volatile uint32_t jiffies = 0U;

static void prvTaskExitError(void)
{
    portDISABLE_INTERRUPTS();
    board_puts("[FATAL] Task returned unexpectedly!\n");
    board_panic_loop();
}

/*
 * Build the exact 19-word context frame expected by {psr, rets, reti} = [sp++]
 * followed by {r15-r0} = [sp++]:
 *   low  -> reti, rets, psr, r0, r1..r15 <- high
 */
StackType_t *pxPortInitialiseStack(StackType_t *pxTopOfStack,
                                   TaskFunction_t pxCode,
                                   void *pvParameters)
{
    StackType_t *top = (StackType_t *)((uintptr_t)pxTopOfStack & ~(uintptr_t)7U);

    for (uint32_t reg = 15U; reg >= 1U; reg--) {
        *--top = (reg << 24) | (reg << 16) | (reg << 8) | reg;
    }

    *--top = (StackType_t)(uintptr_t)pvParameters;      /* r0 */
    *--top = 0U;                                        /* psr */
    *--top = (StackType_t)(uintptr_t)prvTaskExitError;  /* rets */
    *--top = (StackType_t)(uintptr_t)pxCode;            /* reti */

    return top;
}

static void vPortTickISR(void)
{
    uint32_t saved;

    JL_TTMR_CON = 0x41U;
    jiffies++;

    saved = portSET_INTERRUPT_MASK_FROM_ISR();
    if (xTaskIncrementTick() != pdFALSE) {
        portYIELD_FROM_ISR(pdTRUE);
    }
    portCLEAR_INTERRUPT_MASK_FROM_ISR(saved);
}

static void vPortSetupTimerInterrupt(void)
{
    uint32_t period = (uint32_t)(configCPU_CLOCK_HZ / configTICK_RATE_HZ);
    if (period == 0U) {
        period = 1U;
    }

    JL_TTMR_CON = 0x40U;
    JL_TTMR_CNT = 0U;
    JL_TTMR_PRD = period;

    request_irq(IRQ_TICK_TMR_IDX, 0U, vPortTickISR, 0U);
    JL_TTMR_CON = 0x41U;
}

void vPortSwitchContext(void)
{
    JL_ILAT_CLR = 1U;
    vTaskSwitchContext();
}

void vPortYield(void)
{
    JL_ILAT_SET = 1U;
    __asm__ volatile ("csync" ::: "memory");
}

void vPortYieldFromISR(void)
{
    JL_ILAT_SET = 1U;
    __asm__ volatile ("csync" ::: "memory");
}

void vPortEnterCritical(void)
{
    __local_irq_disable();
}

void vPortExitCritical(void)
{
    __local_irq_enable();
}

BaseType_t xPortStartScheduler(void)
{
    vPortSetupTimerInterrupt();

    __local_irq_lock_cnt = 0U;
    xPortSchedulerStarted = 1U;

    vPortStartFirstTask();

    return pdFALSE;
}

void vPortEndScheduler(void)
{
    portDISABLE_INTERRUPTS();
    while (1) {
        __asm__ volatile ("idle");
    }
}

void vPortAssertFailed(const char *file, int line)
{
    (void)line;
    portDISABLE_INTERRUPTS();
    board_puts("[ASSERT] ");
    if (file != NULL) {
        board_puts(file);
    }
    board_puts("\n");
    board_panic_loop();
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    portDISABLE_INTERRUPTS();
    board_puts("[FATAL] Stack overflow in task: ");
    if (pcTaskName != NULL) {
        board_puts(pcTaskName);
    }
    board_puts("\n");
    board_panic_loop();
}

void vApplicationMallocFailedHook(void)
{
    portDISABLE_INTERRUPTS();
    board_puts("[FATAL] FreeRTOS pvPortMalloc failed!\n");
    board_panic_loop();
}

void vApplicationIdleHook(void)
{
    __asm__ volatile ("idle" ::: "memory");
}

#if (configSUPPORT_STATIC_ALLOCATION == 1)
static StaticTask_t xIdleTaskTCB;
static StackType_t uxIdleTaskStack[configMINIMAL_STACK_SIZE];

void vApplicationGetIdleTaskMemory(StaticTask_t **ppxIdleTaskTCBBuffer,
                                   StackType_t **ppxIdleTaskStackBuffer,
                                   uint32_t *pulIdleTaskStackSize)
{
    *ppxIdleTaskTCBBuffer = &xIdleTaskTCB;
    *ppxIdleTaskStackBuffer = uxIdleTaskStack;
    *pulIdleTaskStackSize = configMINIMAL_STACK_SIZE;
}

#if (configUSE_TIMERS == 1)
static StaticTask_t xTimerTaskTCB;
static StackType_t uxTimerTaskStack[configTIMER_TASK_STACK_DEPTH];

void vApplicationGetTimerTaskMemory(StaticTask_t **ppxTimerTaskTCBBuffer,
                                    StackType_t **ppxTimerTaskStackBuffer,
                                    uint32_t *pulTimerTaskStackSize)
{
    *ppxTimerTaskTCBBuffer = &xTimerTaskTCB;
    *ppxTimerTaskStackBuffer = uxTimerTaskStack;
    *pulTimerTaskStackSize = configTIMER_TASK_STACK_DEPTH;
}
#endif
#endif
