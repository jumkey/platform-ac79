#ifndef AC79_OSAL_H
#define AC79_OSAL_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;

#ifndef OS_NO_ERR
#define OS_NO_ERR         0
#define OS_ERR            -1
#define OS_TIMEOUT        11
#define OS_TIMER          12
#define OS_TASKQ          13
#define OS_TASK_NOT_EXIST 14
#define OS_Q_FULL         21
#endif

#ifndef Q_MSG
#define Q_MSG           0x100000
#define Q_EVENT         0x200000
#define Q_USER          0x400000
#endif

/* Sizes match the binary ABI verified against third_party/ac79_min libraries. */
typedef struct {
    int data[19];
} OS_SEM;

typedef struct {
    int data[19];
} OS_MUTEX;

typedef struct {
    int data[22];
} OS_QUEUE;

typedef struct {
    u8  *begin;
    u8  *end;
    u8  *read_ptr;
    u8  *write_ptr;
    u8  *tmp_ptr;
    u32  tmp_len;
    u32  data_len;
    u32  total_len;
} cbuffer_t;

/* Task / thread / queue API */
int thread_fork(const char *thread_name, int prio, int stk_size, u32 q_size,
                int *pid, void (*func)(void *), void *parm);
int thread_kill(int *pid, int mode);
int thread_rpc(int (*condition)(void),
               const char *thread_name,
               int prio,
               int stk_size,
               u32 q_size,
               int *pid,
               void (*func)(void *),
               void *parm,
               void (*thread_complete_cb)(void *),
               void *thread_complete_cb_parm);

int task_create(void (*task)(void *p_arg), void *p_arg, const char *name);
int task_kill(const char *name);

int os_taskq_pend(const char *fmt, int *msg, int msg_size);
int os_taskq_post_type(const char *name, int type, int argc, int *argv);
const char *os_current_task(void);
void *os_current_task_rom(void);
void os_task_yield(void);

extern volatile int cpu1_run_flag;
int sys_low_power_enable(void);

/* Semaphore API */
int os_sem_create(OS_SEM *p_sem, int cnt);
int os_sem_del(OS_SEM *p_sem, int opt);
int os_sem_pend(OS_SEM *p_sem, int timeout);
int os_sem_post(OS_SEM *p_sem);
int os_sem_set(OS_SEM *p_sem, u16 cnt);

/* Mutex API */
int os_mutex_create(OS_MUTEX *p_mutex);
int os_mutex_del(OS_MUTEX *p_mutex, int opt);
int os_mutex_pend(OS_MUTEX *p_mutex, int timeout);
int os_mutex_post(OS_MUTEX *p_mutex);
int os_mutex_valid(OS_MUTEX *p_mutex);

/* Time & timer API */
extern volatile u32 jiffies;
extern const u32 jiffies_unit;

void os_time_dly(int time_tick);
void msleep(unsigned int ms);
void mdelay(unsigned int ms);
void udelay(unsigned int us);
u32 sys_timer_get_ms(void);
int time_lapse(u32 *handle, u32 time_out);

u16 sys_timer_add(void *priv, void (*func)(void *priv), u32 msec);
u16 sys_timeout_add(void *priv, void (*func)(void *priv), u32 msec);
u16 sys_timer_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec);
u16 sys_timeout_add_to_task(const char *task_name, void *priv, void (*func)(void *priv), u32 msec);
void sys_timer_del(u16 id);
void sys_timeout_del(u16 id);
int sys_timer_modify(u16 id, u32 msec);
void sys_timer_re_run(u16 id);
void *sys_timer_get_user_data(u16 id);
void sys_timer_set_user_data(u16 id, void *priv);

u16 usr_timer_add(void *priv, void (*func)(void *priv), u32 msec, u8 priority);
u16 usr_timeout_add(void *priv, void (*func)(void *priv), u32 msec, u8 priority);
void usr_timer_del(u16 id);
void usr_timeout_del(u16 id);
void usr_timer_schedule(void);
void sys_usec_timer_schedule(void);

/* Memory API */
void *malloc(size_t size);
void free(void *ptr);
void *zalloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *ptr, size_t size);
void *ram_malloc(size_t size);
void ram_free(void *ptr);
void *vmalloc(unsigned long size);
void kfree(const void *ptr);
void *kzalloc(unsigned int size, int flags);
size_t xPortGetPhysiceMemorySize(void);

/* Circular buffer API */
void cbuf_init(cbuffer_t *cbuf, void *buf, u32 size);
void cbuf_clear(cbuffer_t *cbuf);
u32 cbuf_get_data_size(cbuffer_t *cbuf);
u32 cbuf_read(cbuffer_t *cbuf, void *buf, u32 len);
u32 cbuf_write(cbuffer_t *cbuf, void *buf, u32 len);
void *cbuf_read_alloc(cbuffer_t *cbuf, u32 *len);
void cbuf_read_updata(cbuffer_t *cbuf, u32 len);
void *cbuf_write_alloc(cbuffer_t *cbuf, u32 *len);
void cbuf_write_updata(cbuffer_t *cbuf, u32 len);

#ifdef __cplusplus
}
#endif

#endif /* AC79_OSAL_H */
