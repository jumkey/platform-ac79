#include "lwip/opt.h"
#include "lwip/sys.h"
#include "lwip/err.h"
#include "osal.h"
#include "irq.h"

static uint32_t s_rng_state = 0x5a17c391U;

uint32_t osal_rand32(void)
{
    uint32_t x = s_rng_state ^ (jiffies * 0x9e3779b9U);
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng_state = x ? x : 0x12345678U;
    return s_rng_state;
}

void sys_init(void)
{
}

u32_t sys_now(void)
{
    return (u32_t)sys_timer_get_ms();
}

u32_t sys_jiffies(void)
{
    return (u32_t)xTaskGetTickCount();
}

sys_prot_t sys_arch_protect(void)
{
    vPortEnterCritical();
    return 0U;
}

void sys_arch_unprotect(sys_prot_t pval)
{
    (void)pval;
    vPortExitCritical();
}

/*------------------- Mutex -------------------*/

err_t sys_mutex_new(sys_mutex_t *mutex)
{
    if (mutex == NULL) {
        return ERR_ARG;
    }
    *mutex = xSemaphoreCreateMutex();
    return (*mutex != NULL) ? ERR_OK : ERR_MEM;
}

void sys_mutex_lock(sys_mutex_t *mutex)
{
    if (mutex != NULL && *mutex != NULL) {
        xSemaphoreTake(*mutex, portMAX_DELAY);
    }
}

void sys_mutex_unlock(sys_mutex_t *mutex)
{
    if (mutex != NULL && *mutex != NULL) {
        xSemaphoreGive(*mutex);
    }
}

void sys_mutex_free(sys_mutex_t *mutex)
{
    if (mutex != NULL && *mutex != NULL) {
        vSemaphoreDelete(*mutex);
        *mutex = NULL;
    }
}

/*------------------- Semaphore -------------------*/

err_t sys_sem_new(sys_sem_t *sem, u8_t count)
{
    if (sem == NULL) {
        return ERR_ARG;
    }
    *sem = xSemaphoreCreateBinary();
    if (*sem == NULL) {
        return ERR_MEM;
    }
    if (count > 0U) {
        xSemaphoreGive(*sem);
    }
    return ERR_OK;
}

void sys_sem_signal(sys_sem_t *sem)
{
    if (sem == NULL || *sem == NULL) {
        return;
    }
    if (cpu_in_irq()) {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(*sem, &woken);
        portYIELD_FROM_ISR(woken);
    } else {
        xSemaphoreGive(*sem);
    }
}

u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout)
{
    if (sem == NULL || *sem == NULL) {
        return SYS_ARCH_TIMEOUT;
    }

    TickType_t start = xTaskGetTickCount();
    TickType_t wait_ticks;
    if (timeout == 0U) {
        wait_ticks = portMAX_DELAY;
    } else {
        wait_ticks = pdMS_TO_TICKS(timeout);
        if (wait_ticks == 0U) {
            wait_ticks = 1U;
        }
    }

    if (xSemaphoreTake(*sem, wait_ticks) != pdTRUE) {
        return SYS_ARCH_TIMEOUT;
    }

    TickType_t elapsed = xTaskGetTickCount() - start;
    return (u32_t)(elapsed * portTICK_PERIOD_MS);
}

void sys_sem_free(sys_sem_t *sem)
{
    if (sem != NULL && *sem != NULL) {
        vSemaphoreDelete(*sem);
        *sem = NULL;
    }
}

/*------------------- Mailbox -------------------*/

err_t sys_mbox_new(sys_mbox_t *mbox, int size)
{
    if (mbox == NULL) {
        return ERR_ARG;
    }
    UBaseType_t len = (size > 0) ? (UBaseType_t)size : 16U;
    *mbox = xQueueCreate(len, sizeof(void *));
    return (*mbox != NULL) ? ERR_OK : ERR_MEM;
}

void sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
    if (mbox != NULL && *mbox != NULL) {
        xQueueSend(*mbox, &msg, portMAX_DELAY);
    }
}

err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
    if (mbox == NULL || *mbox == NULL) {
        return ERR_ARG;
    }
    if (cpu_in_irq()) {
        return sys_mbox_trypost_fromisr(mbox, msg);
    }
    return (xQueueSend(*mbox, &msg, 0U) == pdTRUE) ? ERR_OK : ERR_MEM;
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg)
{
    if (mbox == NULL || *mbox == NULL) {
        return ERR_ARG;
    }
    BaseType_t woken = pdFALSE;
    BaseType_t ok = xQueueSendFromISR(*mbox, &msg, &woken);
    portYIELD_FROM_ISR(woken);
    return (ok == pdTRUE) ? ERR_OK : ERR_MEM;
}

u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout)
{
    if (mbox == NULL || *mbox == NULL) {
        return SYS_ARCH_TIMEOUT;
    }

    void *dummy = NULL;
    void **dst = (msg != NULL) ? msg : &dummy;
    TickType_t start = xTaskGetTickCount();
    TickType_t wait_ticks;

    if (timeout == 0U) {
        wait_ticks = portMAX_DELAY;
    } else {
        wait_ticks = pdMS_TO_TICKS(timeout);
        if (wait_ticks == 0U) {
            wait_ticks = 1U;
        }
    }

    if (xQueueReceive(*mbox, dst, wait_ticks) != pdTRUE) {
        return SYS_ARCH_TIMEOUT;
    }

    TickType_t elapsed = xTaskGetTickCount() - start;
    return (u32_t)(elapsed * portTICK_PERIOD_MS);
}

u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
    if (mbox == NULL || *mbox == NULL) {
        return SYS_MBOX_EMPTY;
    }
    void *dummy = NULL;
    void **dst = (msg != NULL) ? msg : &dummy;
    return (xQueueReceive(*mbox, dst, 0U) == pdTRUE) ? 0U : SYS_MBOX_EMPTY;
}

void sys_mbox_free(sys_mbox_t *mbox)
{
    if (mbox != NULL && *mbox != NULL) {
        vQueueDelete(*mbox);
        *mbox = NULL;
    }
}

/*------------------- Thread -------------------*/

sys_thread_t sys_thread_new(const char *name, lwip_thread_fn thread,
                            void *arg, int stacksize, int prio)
{
    TaskHandle_t h = NULL;
    uint16_t words = (stacksize > 0) ? (uint16_t)((size_t)stacksize / sizeof(StackType_t)) : 1024U;
    if (words < configMINIMAL_STACK_SIZE) {
        words = configMINIMAL_STACK_SIZE;
    }

    UBaseType_t p = (prio <= 0) ? 1U : (UBaseType_t)prio;
    if (p >= configMAX_PRIORITIES) {
        p = configMAX_PRIORITIES - 1U;
    }

    BaseType_t ok = xTaskCreate(thread, name ? name : "lwip", words, arg, p, &h);
    LWIP_ASSERT("sys_thread_new failed", ok == pdPASS);
    return h;
}
