#include "Arduino.h"
#include "board.h"
#include "board_xiaodu.h"
#include "wl82_regs.h"
#include "irq.h"
#include "osal.h"
#include "usb_cdc.h"
#include "FreeRTOS.h"
#include "task.h"

extern "C" void cpp_run_init_array(void);

/* ---- High-resolution 1 us hardware timer micros() ---- */

uint32_t millis(void)
{
    return sys_timer_get_ms();
}

uint32_t micros(void)
{
    uint32_t prd = JL_TTMR_PRD;
    if (prd == 0U || xPortSchedulerStarted == 0U) {
        return sys_timer_get_ms() * 1000U;
    }

    uint32_t j1, cnt, j2;
    do {
        j1 = jiffies;
        cnt = JL_TTMR_CNT;
        j2 = jiffies;
    } while (j1 != j2);

    if (cnt > prd) {
        cnt = prd;
    }
    const uint32_t tick_us = 1000000U / (uint32_t)configTICK_RATE_HZ;
    uint32_t sub_us = (uint32_t)(((uint64_t)cnt * (uint64_t)tick_us) / (uint64_t)prd);
    return j1 * tick_us + sub_us;
}

void delay(uint32_t ms)
{
    msleep((unsigned int)ms);
}

void delayMicroseconds(uint32_t us)
{
    udelay((unsigned int)us);
}

void yield(void)
{
    taskYIELD();
}

/* ---- Safe GPIO helpers ---- */

void pinMode(uint16_t pin, uint8_t mode)
{
    char port_char = (char)((pin >> 8) & 0xFFU);
    uint8_t bit = (uint8_t)(pin & 0xFFU);
    if (mode == OUTPUT) {
        board_gpio_set_output(port_char, bit, 0);
    } else if (mode == INPUT_PULLUP) {
        board_gpio_set_input_mode(port_char, bit, 1);
    } else if (mode == INPUT_PULLDOWN) {
        board_gpio_set_input_mode(port_char, bit, -1);
    } else {
        board_gpio_set_input_mode(port_char, bit, 0);
    }
}

void digitalWrite(uint16_t pin, uint8_t val)
{
    char port_char = (char)((pin >> 8) & 0xFFU);
    uint8_t bit = (uint8_t)(pin & 0xFFU);
    board_gpio_set_output(port_char, bit, (val != 0U) ? 1 : 0);
}

int digitalRead(uint16_t pin)
{
    char port_char = (char)((pin >> 8) & 0xFFU);
    uint8_t bit = (uint8_t)(pin & 0xFFU);
    return board_gpio_read(port_char, bit);
}

/* ---- SAR ADC analogRead() (safe pins only) ---- */

static uint8_t s_adc_res_bits = 10U;

void analogReadResolution(uint8_t bits)
{
    if (bits < 8U) bits = 8U;
    if (bits > 16U) bits = 16U;
    s_adc_res_bits = bits;
}

int analogRead(uint16_t pin)
{
    uint8_t ch = 0xFFU;
    JL_PORT_TypeDef *port = nullptr;
    uint8_t bit = (uint8_t)(pin & 0xFFU);

    if (pin == PIN_PA7) {
        ch = 0x0U;
        port = JL_PORTA;
    } else if (pin == PIN_PC1) {
        ch = 0x7U;
        port = JL_PORTC;
    } else if (pin == PIN_PC9) {
        ch = 0x8U;
        port = JL_PORTC;
    } else if (pin == PIN_PC10) {
        ch = 0x9U;
        port = JL_PORTC;
    } else {
        return -1;
    }

    uint32_t mask = 1U << bit;
    port->DIR |= mask;
    port->DIE &= ~mask;
    port->PU  &= ~mask;
    port->PD  &= ~mask;

    uint16_t raw = sar_adc_read(ch);
    if (s_adc_res_bits == 10U) {
        return (int)raw;
    }
    if (s_adc_res_bits > 10U) {
        return (int)((uint32_t)raw << (s_adc_res_bits - 10U));
    }
    return (int)((uint32_t)raw >> (10U - s_adc_res_bits));
}

/* ---- Software multi-channel PWM analogWrite() & GPIO attachInterrupt() ---- */

enum { MAX_PWM_CH = 8, MAX_EXTI_CH = 8 };

struct PwmSlot {
    bool active;
    uint16_t pin;
    uint16_t duty;
    uint16_t max_duty;
    uint32_t period_us;
};

struct ExtiSlot {
    bool active;
    uint16_t pin;
    int mode;
    int last_level;
    void (*fn_void)(void);
    void (*fn_arg)(void *);
    void *arg;
};

static PwmSlot s_pwm[MAX_PWM_CH];
static ExtiSlot s_exti[MAX_EXTI_CH];
static uint8_t s_pwm_res_bits = 8U;
static uint32_t s_pwm_freq_hz = 500U;
static volatile bool s_gpio_service_started = false;

static void gpio_service_task(void *arg)
{
    (void)arg;
    for (;;) {
        bool any_pwm = false;
        uint32_t now_us = micros();

        for (int i = 0; i < MAX_PWM_CH; i++) {
            if (!s_pwm[i].active) {
                continue;
            }
            any_pwm = true;
            uint32_t period = s_pwm[i].period_us;
            uint32_t phase = now_us % period;
            uint32_t high_us = (uint32_t)(((uint64_t)period * s_pwm[i].duty) / s_pwm[i].max_duty);
            digitalWrite(s_pwm[i].pin, (phase < high_us) ? HIGH : LOW);
        }

        for (int i = 0; i < MAX_EXTI_CH; i++) {
            if (!s_exti[i].active) {
                continue;
            }
            int cur = digitalRead(s_exti[i].pin);
            if (cur < 0) {
                continue;
            }
            int prev = s_exti[i].last_level;
            if (cur != prev) {
                s_exti[i].last_level = cur;
                bool fire = false;
                if (s_exti[i].mode == CHANGE) {
                    fire = true;
                } else if (s_exti[i].mode == RISING && prev == 0 && cur == 1) {
                    fire = true;
                } else if (s_exti[i].mode == FALLING && prev == 1 && cur == 0) {
                    fire = true;
                }
                if (fire) {
                    if (s_exti[i].fn_void != nullptr) {
                        s_exti[i].fn_void();
                    } else if (s_exti[i].fn_arg != nullptr) {
                        s_exti[i].fn_arg(s_exti[i].arg);
                    }
                }
            }
        }

        if (any_pwm) {
            udelay(100U);
            taskYIELD();
        } else {
            vTaskDelay(1);
        }
    }
}

static void ensure_gpio_service_started(void)
{
    if (!s_gpio_service_started) {
        s_gpio_service_started = true;
        thread_fork("gpio_svc", 2, 1024, 0U, nullptr, gpio_service_task, nullptr);
    }
}

void analogWriteResolution(uint8_t bits)
{
    if (bits < 4U) bits = 4U;
    if (bits > 12U) bits = 12U;
    s_pwm_res_bits = bits;
}

void analogWriteFrequency(uint32_t freq_hz)
{
    if (freq_hz < 10U) freq_hz = 10U;
    if (freq_hz > 5000U) freq_hz = 5000U;
    s_pwm_freq_hz = freq_hz;
}

void analogWrite(uint16_t pin, int value)
{
    uint16_t max_val = (uint16_t)((1U << s_pwm_res_bits) - 1U);
    if (value < 0) value = 0;
    if ((uint32_t)value > max_val) value = (int)max_val;

    pinMode(pin, OUTPUT);

    int slot = -1;
    int empty = -1;
    for (int i = 0; i < MAX_PWM_CH; i++) {
        if (s_pwm[i].active && s_pwm[i].pin == pin) {
            slot = i;
            break;
        }
        if (!s_pwm[i].active && empty < 0) {
            empty = i;
        }
    }

    if (value == 0 || (uint16_t)value == max_val) {
        if (slot >= 0) {
            s_pwm[slot].active = false;
        }
        digitalWrite(pin, (value == 0) ? LOW : HIGH);
        return;
    }

    int idx = (slot >= 0) ? slot : empty;
    if (idx < 0) {
        return;
    }
    s_pwm[idx].pin = pin;
    s_pwm[idx].duty = (uint16_t)value;
    s_pwm[idx].max_duty = max_val;
    s_pwm[idx].period_us = 1000000U / s_pwm_freq_hz;
    s_pwm[idx].active = true;
    ensure_gpio_service_started();
}

static void attach_interrupt_common(int interruptNum, void (*fn_void)(void),
                                    void (*fn_arg)(void *), void *arg, int mode)
{
    if (interruptNum <= 0 || (fn_void == nullptr && fn_arg == nullptr)) {
        return;
    }
    uint16_t pin = (uint16_t)interruptNum;
    int cur = digitalRead(pin);
    if (cur < 0) {
        return; /* Protected / invalid pin */
    }

    int slot = -1;
    int empty = -1;
    for (int i = 0; i < MAX_EXTI_CH; i++) {
        if (s_exti[i].active && s_exti[i].pin == pin) {
            slot = i;
            break;
        }
        if (!s_exti[i].active && empty < 0) {
            empty = i;
        }
    }
    int idx = (slot >= 0) ? slot : empty;
    if (idx < 0) {
        return;
    }
    s_exti[idx].pin = pin;
    s_exti[idx].mode = mode;
    s_exti[idx].last_level = cur;
    s_exti[idx].fn_void = fn_void;
    s_exti[idx].fn_arg = fn_arg;
    s_exti[idx].arg = arg;
    s_exti[idx].active = true;
    ensure_gpio_service_started();
}

void attachInterrupt(int interruptNum, void (*userFunc)(void), int mode)
{
    attach_interrupt_common(interruptNum, userFunc, nullptr, nullptr, mode);
}

void attachInterruptArg(int interruptNum, void (*userFunc)(void *), void *arg, int mode)
{
    attach_interrupt_common(interruptNum, nullptr, userFunc, arg, mode);
}

void detachInterrupt(int interruptNum)
{
    uint16_t pin = (uint16_t)interruptNum;
    for (int i = 0; i < MAX_EXTI_CH; i++) {
        if (s_exti[i].active && s_exti[i].pin == pin) {
            s_exti[i].active = false;
            s_exti[i].fn_void = nullptr;
            s_exti[i].fn_arg = nullptr;
            s_exti[i].arg = nullptr;
        }
    }
}

/* ---- System boot & Arduino task entry ---- */

static void usb_cdc_task(void *arg)
{
    (void)arg;
    uint32_t fast_loops = 0U;
    usb_cdc_init();
    while (1) {
        usb_cdc_poll();
        if (usb_cdc_is_enumerating() && sys_timer_get_ms() < 15000U) {
            fast_loops++;
            if ((fast_loops % 10U) == 0U) {
                vTaskDelay(1);
            } else {
                udelay(200U);
                taskYIELD();
            }
        } else {
            vTaskDelay(1);
        }
    }
}

static void arduino_task(void *arg)
{
    (void)arg;
    setup();
    for (;;) {
        loop();
        yield();
    }
}

extern "C" void c_main(struct boot_device_info *info)
{
    board_init_memory();
    board_early_init(info);
    board_xiaodu_init();
    irq_init();

    const struct boot_device_info *bi = board_get_boot_info();
    board_printf("\n=== AC79 Open-Source Arduino/FreeRTOS Bank 2 Boot ===\n");
    board_printf("[BOOT] sfc_base_addr=0x%08x app_addr=0x%08x chip_id=0x%04x reg_chip_id=0x%08x\n",
                 bi->sfc.sfc_base_addr, bi->sfc.app_addr,
                 (uint32_t)bi->chip_id, JL_CHIP_ID);

    board_enable_dcdc14();
    cpp_run_init_array();

    thread_fork("usb_cdc", 29, 1024, 4U, nullptr, usb_cdc_task, nullptr);
    thread_fork("arduino_app", 12, 8192, 8U, nullptr, arduino_task, nullptr);

    vTaskStartScheduler();

    board_puts("[FATAL] Scheduler exited!\n");
    while (1) {
        __asm__ volatile ("idle");
    }
}
