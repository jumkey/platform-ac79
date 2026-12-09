#ifndef PORTMACRO_H
#define PORTMACRO_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Type definitions for PI32v2 (32-bit little-endian). */
#define portCHAR                char
#define portFLOAT               float
#define portDOUBLE              double
#define portLONG                long
#define portSHORT               short
#define portSTACK_TYPE          uint32_t
#define portBASE_TYPE           int32_t

typedef portSTACK_TYPE          StackType_t;
typedef portBASE_TYPE           BaseType_t;
typedef uint32_t                UBaseType_t;

#if (configUSE_16_BIT_TICKS == 1)
    typedef uint16_t TickType_t;
    #define portMAX_DELAY (TickType_t)0xffffU
#else
    typedef uint32_t TickType_t;
    #define portMAX_DELAY (TickType_t)0xffffffffUL
    #define portTICK_TYPE_IS_ATOMIC 1
#endif

/* Architecture specifics. */
#define portSTACK_GROWTH        (-1)
#define portTICK_PERIOD_MS      ((TickType_t)(1000U / configTICK_RATE_HZ))
#define portBYTE_ALIGNMENT      8
#define portPOINTER_SIZE_TYPE   uint32_t

#define portNOP()               __asm__ volatile ("nop")
#define portMEMORY_BARRIER()    __asm__ volatile ("" ::: "memory")

/* Scheduler and critical section entry points (implemented in port.c / irq.c). */
void vPortYield(void);
void vPortYieldFromISR(void);
void vPortEnterCritical(void);
void vPortExitCritical(void);
uint32_t ulPortSetInterruptMaskFromISR(void);
void vPortClearInterruptMaskFromISR(uint32_t ulSavedIcfg);

#define portYIELD()                         vPortYield()
#define portEND_SWITCHING_ISR(xSwitchReq)   do { if ((xSwitchReq) != pdFALSE) { vPortYieldFromISR(); } } while (0)
#define portYIELD_FROM_ISR(xSwitchReq)      portEND_SWITCHING_ISR(xSwitchReq)

#define portDISABLE_INTERRUPTS()            __asm__ volatile ("cli" ::: "memory")
#define portENABLE_INTERRUPTS()             __asm__ volatile ("sti" ::: "memory")

#define portSET_INTERRUPT_MASK_FROM_ISR()       ulPortSetInterruptMaskFromISR()
#define portCLEAR_INTERRUPT_MASK_FROM_ISR(x)    vPortClearInterruptMaskFromISR(x)

#define portENTER_CRITICAL()                vPortEnterCritical()
#define portEXIT_CRITICAL()                 vPortExitCritical()

/* Task function macros as described on the FreeRTOS.org WEB site. */
#define portTASK_FUNCTION_PROTO(vFunction, pvParameters) void vFunction(void *pvParameters)
#define portTASK_FUNCTION(vFunction, pvParameters)       void vFunction(void *pvParameters)

#ifdef __cplusplus
}
#endif

#endif /* PORTMACRO_H */
