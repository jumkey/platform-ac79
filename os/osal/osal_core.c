#include "osal.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "irq.h"

#include <string.h>

_Static_assert(sizeof(StaticSemaphore_t) <= sizeof(OS_SEM), "OS_SEM too small for StaticSemaphore_t");
_Static_assert(sizeof(StaticSemaphore_t) <= sizeof(OS_MUTEX), "OS_MUTEX too small for StaticSemaphore_t");
_Static_assert(sizeof(OS_SEM) == 76, "OS_SEM ABI size mismatch");
_Static_assert(sizeof(OS_MUTEX) == 76, "OS_MUTEX ABI size mismatch");
_Static_assert(sizeof(OS_QUEUE) == 88, "OS_QUEUE ABI size mismatch");

#define OSAL_MAX_TASKS      32U
#define OSAL_TASKQ_ARGS_MAX 16U
#define OSAL_TASK_NAME_MAX  48U

typedef struct {
    int type;
    int argc;
    int argv[OSAL_TASKQ_ARGS_MAX];
} osal_msg_t;

typedef struct {
    u8              used;
    char            name[OSAL_TASK_NAME_MAX];
    TaskHandle_t    handle;
    QueueHandle_t   queue;
    int             (*condition)(void);
    void            (*entry)(void *);
    void           *parm;
    void            (*complete_cb)(void *);
    void           *complete_parm;
} osal_task_slot_t;

static osal_task_slot_t s_tasks[OSAL_MAX_TASKS];
static u32 s_rpc_seq;

volatile int cpu1_run_flag = 0;

static osal_task_slot_t *find_task_by_name(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    for (u32 i = 0; i < OSAL_MAX_TASKS; i++) {
        if (s_tasks[i].used && strncmp(s_tasks[i].name, name, OSAL_TASK_NAME_MAX) == 0) {
            return &s_tasks[i];
        }
    }
    return NULL;
}

static osal_task_slot_t *find_task_by_handle(TaskHandle_t h)
{
    for (u32 i = 0; i < OSAL_MAX_TASKS; i++) {
        if (s_tasks[i].used && s_tasks[i].handle == h) {
            return &s_tasks[i];
        }
    }
    return NULL;
}

static void osal_task_trampoline(void *arg)
{
    osal_task_slot_t *slot = (osal_task_slot_t *)arg;
    int (*cond)(void) = slot->condition;
    void (*fn)(void *) = slot->entry;
    void *parm = slot->parm;
    void (*complete_cb)(void *) = slot->complete_cb;
    void *complete_parm = slot->complete_parm;

    if (cond != NULL) {
        while (cond() == 0) {
            vTaskDelay(1U);
        }
    }

    if (fn != NULL) {
        fn(parm);
    }

    taskENTER_CRITICAL();
    if (slot->queue != NULL) {
        vQueueDelete(slot->queue);
        slot->queue = NULL;
    }
    slot->used = 0U;
    slot->handle = NULL;
    taskEXIT_CRITICAL();

    if (complete_cb != NULL) {
        complete_cb(complete_parm);
    }

    vTaskDelete(NULL);
}

static void format_rpc_name(char *dst, u32 seq)
{
    static const char hex[] = "0123456789abcdef";
    dst[0] = 'r';
    dst[1] = 'p';
    dst[2] = 'c';
    dst[3] = '_';
    for (int i = 0; i < 8; i++) {
        dst[4 + i] = hex[(seq >> ((7 - i) * 4)) & 0xFU];
    }
    dst[12] = '\0';
}

int thread_rpc(int (*condition)(void),
               const char *thread_name,
               int prio,
               int stk_size,
               u32 q_size,
               int *pid,
               void (*func)(void *),
               void *parm,
               void (*thread_complete_cb)(void *),
               void *thread_complete_cb_parm)
{
    osal_task_slot_t *slot = NULL;
    UBaseType_t freertos_prio;
    uint16_t stack_words;
    u32 rpc_seq = 0U;

    if (func == NULL) {
        return OS_ERR;
    }

    taskENTER_CRITICAL();
    for (u32 i = 0; i < OSAL_MAX_TASKS; i++) {
        if (!s_tasks[i].used) {
            slot = &s_tasks[i];
            memset(slot, 0, sizeof(*slot));
            slot->used = 1U;
            break;
        }
    }
    if (slot != NULL && (thread_name == NULL || thread_name[0] == '\0')) {
        rpc_seq = ++s_rpc_seq;
    }
    taskEXIT_CRITICAL();

    if (slot == NULL) {
        return OS_ERR;
    }

    if (thread_name == NULL || thread_name[0] == '\0') {
        format_rpc_name(slot->name, rpc_seq);
    } else {
        size_t n = strlen(thread_name);
        if (n >= OSAL_TASK_NAME_MAX) {
            n = OSAL_TASK_NAME_MAX - 1U;
        }
        memcpy(slot->name, thread_name, n);
        slot->name[n] = '\0';
    }

    slot->condition = condition;
    slot->entry = func;
    slot->parm = parm;
    slot->complete_cb = thread_complete_cb;
    slot->complete_parm = thread_complete_cb_parm;

    if (q_size > 0U) {
        slot->queue = xQueueCreate((UBaseType_t)q_size, sizeof(osal_msg_t));
        if (slot->queue == NULL) {
            slot->used = 0U;
            return OS_ERR;
        }
    }

    if (prio <= 0) {
        freertos_prio = 1U;
    } else if (prio >= (int)(configMAX_PRIORITIES - 1)) {
        freertos_prio = (UBaseType_t)(configMAX_PRIORITIES - 2);
    } else {
        freertos_prio = (UBaseType_t)prio;
    }

    stack_words = (stk_size < 1024) ? 1024U : (uint16_t)stk_size;

    BaseType_t rc = xTaskCreate(osal_task_trampoline,
                                slot->name,
                                stack_words,
                                slot,
                                freertos_prio,
                                &slot->handle);
    if (rc != pdPASS) {
        if (slot->queue != NULL) {
            vQueueDelete(slot->queue);
            slot->queue = NULL;
        }
        slot->used = 0U;
        return OS_ERR;
    }

    if (pid != NULL) {
        *pid = (int)(slot - s_tasks) + 1;
    }
    return OS_NO_ERR;
}

int thread_fork(const char *thread_name, int prio, int stk_size, u32 q_size,
                int *pid, void (*func)(void *), void *parm)
{
    if (thread_name == NULL) {
        return OS_ERR;
    }
    return thread_rpc(NULL, thread_name, prio, stk_size, q_size, pid, func, parm, NULL, NULL);
}

int thread_kill(int *pid, int mode)
{
    (void)mode;
    if (pid == NULL || *pid <= 0 || *pid > (int)OSAL_MAX_TASKS) {
        return OS_TASK_NOT_EXIST;
    }

    osal_task_slot_t *slot = &s_tasks[*pid - 1];
    TaskHandle_t h = NULL;

    taskENTER_CRITICAL();
    if (slot->used) {
        h = slot->handle;
        if (slot->queue != NULL) {
            vQueueDelete(slot->queue);
            slot->queue = NULL;
        }
        slot->used = 0U;
        slot->handle = NULL;
    }
    taskEXIT_CRITICAL();

    if (h == NULL) {
        return OS_TASK_NOT_EXIST;
    }
    *pid = 0;
    vTaskDelete(h);
    return OS_NO_ERR;
}

int task_create(void (*task)(void *p_arg), void *p_arg, const char *name)
{
    return thread_fork(name ? name : "task", 10, 1024, 16U, NULL, task, p_arg);
}

int task_kill(const char *name)
{
    osal_task_slot_t *slot;
    TaskHandle_t h = NULL;

    taskENTER_CRITICAL();
    slot = find_task_by_name(name);
    if (slot != NULL) {
        h = slot->handle;
        if (slot->queue != NULL) {
            vQueueDelete(slot->queue);
            slot->queue = NULL;
        }
        slot->used = 0U;
        slot->handle = NULL;
    }
    taskEXIT_CRITICAL();

    if (h == NULL) {
        return OS_TASK_NOT_EXIST;
    }
    vTaskDelete(h);
    return OS_NO_ERR;
}

int os_taskq_pend(const char *fmt, int *msg, int msg_size)
{
    (void)fmt;
    osal_task_slot_t *slot = find_task_by_handle(xTaskGetCurrentTaskHandle());
    if (slot == NULL || slot->queue == NULL || msg == NULL || msg_size < 1) {
        return OS_ERR;
    }

    osal_msg_t qmsg;
    if (xQueueReceive(slot->queue, &qmsg, portMAX_DELAY) != pdTRUE) {
        return OS_TIMEOUT;
    }

    msg[0] = qmsg.type;
    int copy = qmsg.argc;
    if (copy > (int)OSAL_TASKQ_ARGS_MAX) {
        copy = (int)OSAL_TASKQ_ARGS_MAX;
    }
    if (copy > msg_size - 1) {
        copy = msg_size - 1;
    }
    for (int i = 0; i < copy; i++) {
        msg[1 + i] = qmsg.argv[i];
    }
    return OS_TASKQ;
}

int os_taskq_post_type(const char *name, int type, int argc, int *argv)
{
    osal_task_slot_t *slot = find_task_by_name(name);
    if (slot == NULL || slot->queue == NULL) {
        return OS_TASK_NOT_EXIST;
    }

    osal_msg_t qmsg;
    memset(&qmsg, 0, sizeof(qmsg));
    qmsg.type = type;
    if (argc < 0) {
        argc = 0;
    }
    if (argc > (int)OSAL_TASKQ_ARGS_MAX) {
        argc = (int)OSAL_TASKQ_ARGS_MAX;
    }
    qmsg.argc = argc;
    for (int i = 0; i < argc && argv != NULL; i++) {
        qmsg.argv[i] = argv[i];
    }

    if (cpu_in_irq()) {
        BaseType_t woken = pdFALSE;
        if (xQueueSendFromISR(slot->queue, &qmsg, &woken) != pdTRUE) {
            return OS_Q_FULL;
        }
        portYIELD_FROM_ISR(woken);
        return OS_NO_ERR;
    }

    if (xQueueSend(slot->queue, &qmsg, 0U) != pdTRUE) {
        return OS_Q_FULL;
    }
    return OS_NO_ERR;
}

const char *os_current_task(void)
{
    return pcTaskGetName(NULL);
}

void *os_current_task_rom(void)
{
    return (void *)xTaskGetCurrentTaskHandle();
}

void os_task_yield(void)
{
    taskYIELD();
}

int sys_low_power_enable(void)
{
    return 0;
}

/*------------------- Semaphores -------------------*/

int os_sem_create(OS_SEM *p_sem, int cnt)
{
    if (p_sem == NULL) {
        return OS_ERR;
    }
    memset(p_sem, 0, sizeof(*p_sem));
    SemaphoreHandle_t h = xSemaphoreCreateCountingStatic(
        0x7fffffffU,
        (cnt > 0) ? (UBaseType_t)cnt : 0U,
        (StaticSemaphore_t *)p_sem);
    return (h != NULL) ? OS_NO_ERR : OS_ERR;
}

int os_sem_del(OS_SEM *p_sem, int opt)
{
    (void)opt;
    if (p_sem == NULL) {
        return OS_ERR;
    }
    vSemaphoreDelete((SemaphoreHandle_t)p_sem);
    memset(p_sem, 0, sizeof(*p_sem));
    return OS_NO_ERR;
}

int os_sem_pend(OS_SEM *p_sem, int timeout)
{
    if (p_sem == NULL) {
        return OS_ERR;
    }
    TickType_t ticks = (timeout == 0) ? portMAX_DELAY : ((timeout < 0) ? 0U : (TickType_t)timeout);
    return (xSemaphoreTake((SemaphoreHandle_t)p_sem, ticks) == pdTRUE)
           ? OS_NO_ERR
           : OS_TIMEOUT;
}

int os_sem_post(OS_SEM *p_sem)
{
    if (p_sem == NULL) {
        return OS_ERR;
    }
    if (cpu_in_irq()) {
        BaseType_t woken = pdFALSE;
        BaseType_t rc = xSemaphoreGiveFromISR((SemaphoreHandle_t)p_sem, &woken);
        portYIELD_FROM_ISR(woken);
        return (rc == pdTRUE) ? OS_NO_ERR : OS_ERR;
    }
    return (xSemaphoreGive((SemaphoreHandle_t)p_sem) == pdTRUE) ? OS_NO_ERR : OS_ERR;
}

int os_sem_set(OS_SEM *p_sem, u16 cnt)
{
    if (p_sem == NULL) {
        return OS_ERR;
    }
    xQueueReset((QueueHandle_t)p_sem);
    for (u16 i = 0; i < cnt; i++) {
        if (xSemaphoreGive((SemaphoreHandle_t)p_sem) != pdTRUE) {
            return OS_ERR;
        }
    }
    return OS_NO_ERR;
}

/*------------------- Mutexes (recursive for SDK safety) -------------------*/

int os_mutex_create(OS_MUTEX *p_mutex)
{
    if (p_mutex == NULL) {
        return OS_ERR;
    }
    memset(p_mutex, 0, sizeof(*p_mutex));
    SemaphoreHandle_t h = xSemaphoreCreateRecursiveMutexStatic((StaticSemaphore_t *)p_mutex);
    return (h != NULL) ? OS_NO_ERR : OS_ERR;
}

int os_mutex_del(OS_MUTEX *p_mutex, int opt)
{
    (void)opt;
    if (p_mutex == NULL) {
        return OS_ERR;
    }
    vSemaphoreDelete((SemaphoreHandle_t)p_mutex);
    memset(p_mutex, 0, sizeof(*p_mutex));
    return OS_NO_ERR;
}

int os_mutex_pend(OS_MUTEX *p_mutex, int timeout)
{
    if (p_mutex == NULL) {
        return OS_ERR;
    }
    TickType_t ticks = (timeout == 0) ? portMAX_DELAY : ((timeout < 0) ? 0U : (TickType_t)timeout);
    return (xSemaphoreTakeRecursive((SemaphoreHandle_t)p_mutex, ticks) == pdTRUE)
           ? OS_NO_ERR
           : OS_TIMEOUT;
}

int os_mutex_post(OS_MUTEX *p_mutex)
{
    if (p_mutex == NULL) {
        return OS_ERR;
    }
    return (xSemaphoreGiveRecursive((SemaphoreHandle_t)p_mutex) == pdTRUE)
           ? OS_NO_ERR
           : OS_ERR;
}

int os_mutex_valid(OS_MUTEX *p_mutex)
{
    if (p_mutex == NULL) {
        return 0;
    }
    const u32 *words = (const u32 *)p_mutex;
    for (size_t i = 0; i < sizeof(*p_mutex) / sizeof(u32); i++) {
        if (words[i] != 0U) {
            return 1;
        }
    }
    return 0;
}
