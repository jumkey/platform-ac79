#include "osal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "timers.h"
#include "irq.h"

#include <string.h>

const u32 jiffies_unit = portTICK_PERIOD_MS;

#define OSAL_MAX_TIMERS 64U

typedef struct {
    u8            used;
    u8            one_shot;
    TimerHandle_t handle;
    void          (*func)(void *);
    void         *priv;
    u32           msec;
} osal_timer_slot_t;

static osal_timer_slot_t s_timers[OSAL_MAX_TIMERS];

void os_time_dly(int time_tick)
{
    if (time_tick > 0) {
        vTaskDelay((TickType_t)time_tick);
    }
}

void msleep(unsigned int ms)
{
    if (ms == 0U) {
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks == 0U) {
        ticks = 1U;
    }
    vTaskDelay(ticks);
}

void udelay(unsigned int us)
{
    /* Calibrated for 320 MHz AC791N (matches cpu.a delay_us: sys_clk / 8000000). */
    if (us == 0U) {
        return;
    }
    uint32_t cnt = us * 40U;
    __asm__ volatile (
        "1:\n\t"
        "nop\n\t"
        "%0 += -1\n\t"
        "if (%0 != 0) goto 1b\n\t"
        : "+r"(cnt)
        :
        : "memory"
    );
}

void mdelay(unsigned int ms)
{
    while (ms--) {
        udelay(1000U);
    }
}

u32 sys_timer_get_ms(void)
{
    if (xPortSchedulerStarted == 0U) {
        return jiffies * portTICK_PERIOD_MS;
    }
    if (cpu_in_irq()) {
        return (u32)(xTaskGetTickCountFromISR() * portTICK_PERIOD_MS);
    }
    return (u32)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

int time_lapse(u32 *handle, u32 time_out)
{
    u32 now = sys_timer_get_ms();
    if (handle == NULL) {
        return 0;
    }
    if (*handle == 0U) {
        *handle = (now == 0U) ? 1U : now;
        return 0;
    }
    if ((u32)(now - *handle) >= time_out) {
        *handle = (now == 0U) ? 1U : now;
        return 1;
    }
    return 0;
}

static void osal_timer_cb(TimerHandle_t xTimer)
{
    u16 id = (u16)(uintptr_t)pvTimerGetTimerID(xTimer);
    if (id == 0U || id > OSAL_MAX_TIMERS) {
        return;
    }

    osal_timer_slot_t *slot = &s_timers[id - 1U];
    void (*fn)(void *) = NULL;
    void *priv = NULL;
    u8 one_shot = 0U;

    taskENTER_CRITICAL();
    if (slot->used) {
        fn = slot->func;
        priv = slot->priv;
        one_shot = slot->one_shot;
        if (one_shot) {
            slot->used = 0U;
            slot->handle = NULL;
        }
    }
    taskEXIT_CRITICAL();

    if (fn != NULL) {
        fn(priv);
    }
    if (one_shot) {
        xTimerDelete(xTimer, 0U);
    }
}

static u16 timer_create_common(void *priv, void (*func)(void *priv), u32 msec, u8 one_shot)
{
    if (func == NULL) {
        return 0U;
    }

    osal_timer_slot_t *slot = NULL;
    u16 id = 0U;

    taskENTER_CRITICAL();
    for (u16 i = 0; i < OSAL_MAX_TIMERS; i++) {
        if (!s_timers[i].used) {
            slot = &s_timers[i];
            memset(slot, 0, sizeof(*slot));
            slot->used = 1U;
            id = (u16)(i + 1U);
            break;
        }
    }
    taskEXIT_CRITICAL();

    if (slot == NULL) {
        return 0U;
    }

    TickType_t period = pdMS_TO_TICKS(msec);
    if (period == 0U) {
        period = 1U;
    }

    slot->one_shot = one_shot;
    slot->func = func;
    slot->priv = priv;
    slot->msec = msec;
    slot->handle = xTimerCreate(one_shot ? "osal_to" : "osal_tmr",
                                period,
                                one_shot ? pdFALSE : pdTRUE,
                                (void *)(uintptr_t)id,
                                osal_timer_cb);
    if (slot->handle == NULL) {
        slot->used = 0U;
        return 0U;
    }

    if (xTimerStart(slot->handle, portMAX_DELAY) != pdPASS) {
        xTimerDelete(slot->handle, 0U);
        slot->used = 0U;
        slot->handle = NULL;
        return 0U;
    }

    return id;
}

u16 sys_timer_add(void *priv, void (*func)(void *priv), u32 msec)
{
    return timer_create_common(priv, func, msec, 0U);
}

u16 sys_timeout_add(void *priv, void (*func)(void *priv), u32 msec)
{
    return timer_create_common(priv, func, msec, 1U);
}

u16 sys_timer_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec)
{
    (void)task_name;
    return sys_timer_add(priv, func, msec);
}

u16 sys_timeout_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec)
{
    (void)task_name;
    return sys_timeout_add(priv, func, msec);
}

void sys_timer_del(u16 id)
{
    if (id == 0U || id > OSAL_MAX_TIMERS) {
        return;
    }

    osal_timer_slot_t *slot = &s_timers[id - 1U];
    TimerHandle_t h = NULL;

    taskENTER_CRITICAL();
    if (slot->used) {
        h = slot->handle;
        slot->used = 0U;
        slot->handle = NULL;
    }
    taskEXIT_CRITICAL();

    if (h != NULL) {
        xTimerDelete(h, 0U);
    }
}

void sys_timeout_del(u16 id)
{
    sys_timer_del(id);
}

int sys_timer_modify(u16 id, u32 msec)
{
    if (id == 0U || id > OSAL_MAX_TIMERS) {
        return OS_ERR;
    }
    osal_timer_slot_t *slot = &s_timers[id - 1U];
    if (!slot->used || slot->handle == NULL) {
        return OS_ERR;
    }

    TickType_t period = pdMS_TO_TICKS(msec);
    if (period == 0U) {
        period = 1U;
    }
    slot->msec = msec;
    return (xTimerChangePeriod(slot->handle, period, portMAX_DELAY) == pdPASS)
           ? OS_NO_ERR
           : OS_ERR;
}

void sys_timer_re_run(u16 id)
{
    if (id == 0U || id > OSAL_MAX_TIMERS) {
        return;
    }
    osal_timer_slot_t *slot = &s_timers[id - 1U];
    if (slot->used && slot->handle != NULL) {
        xTimerReset(slot->handle, portMAX_DELAY);
    }
}

void *sys_timer_get_user_data(u16 id)
{
    if (id == 0U || id > OSAL_MAX_TIMERS || !s_timers[id - 1U].used) {
        return NULL;
    }
    return s_timers[id - 1U].priv;
}

void sys_timer_set_user_data(u16 id, void *priv)
{
    if (id == 0U || id > OSAL_MAX_TIMERS || !s_timers[id - 1U].used) {
        return;
    }
    s_timers[id - 1U].priv = priv;
}

u16 usr_timer_add(void *priv, void (*func)(void *priv), u32 msec, u8 priority)
{
    (void)priority;
    return sys_timer_add(priv, func, msec);
}

u16 usr_timeout_add(void *priv, void (*func)(void *priv), u32 msec, u8 priority)
{
    (void)priority;
    return sys_timeout_add(priv, func, msec);
}

void usr_timer_del(u16 id)
{
    sys_timer_del(id);
}

void usr_timeout_del(u16 id)
{
    sys_timeout_del(id);
}

void usr_timer_schedule(void)
{
}

void sys_usec_timer_schedule(void)
{
}
