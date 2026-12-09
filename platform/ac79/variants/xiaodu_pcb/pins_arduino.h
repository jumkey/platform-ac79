#ifndef AC79_VARIANT_XIAODU_PCB_PINS_H
#define AC79_VARIANT_XIAODU_PCB_PINS_H

#include <stdint.h>

#define AC79_PIN(port_char, bit) \
    ((uint16_t)(((uint16_t)(uint8_t)(port_char) << 8) | ((uint16_t)(bit) & 0xFFU)))

/* Confirmed free GPIO pins on Xiaodu PCB (bonded/critical pads excluded). */
static const uint16_t PIN_PC1  = AC79_PIN('C', 1);
static const uint16_t PIN_PC2  = AC79_PIN('C', 2);
static const uint16_t PIN_PC6  = AC79_PIN('C', 6);
static const uint16_t PIN_PC7  = AC79_PIN('C', 7);
static const uint16_t PIN_PC8  = AC79_PIN('C', 8);
static const uint16_t PIN_PC9  = AC79_PIN('C', 9);
static const uint16_t PIN_PC10 = AC79_PIN('C', 10);

static const uint16_t PIN_PA0  = AC79_PIN('A', 0);
static const uint16_t PIN_PA1  = AC79_PIN('A', 1);
static const uint16_t PIN_PA2  = AC79_PIN('A', 2);
static const uint16_t PIN_PA3  = AC79_PIN('A', 3);
static const uint16_t PIN_PA5  = AC79_PIN('A', 5);
static const uint16_t PIN_PA6  = AC79_PIN('A', 6);
static const uint16_t PIN_PA7  = AC79_PIN('A', 7);
static const uint16_t PIN_PA9  = AC79_PIN('A', 9);

/* Standard Arduino board-level default peripheral pins */
static const uint16_t SDA         = PIN_PC1;
static const uint16_t SCL         = PIN_PC2;
static const uint16_t SCK         = PIN_PC6;
static const uint16_t MISO        = PIN_PC7;
static const uint16_t MOSI        = PIN_PC8;
static const uint16_t SS          = PIN_PC9;
static const uint16_t LED_BUILTIN = PIN_PA1;

/* Safe SAR ADC capable pins */
static const uint16_t A0 = PIN_PA7;
static const uint16_t A1 = PIN_PC1;
static const uint16_t A2 = PIN_PC9;
static const uint16_t A3 = PIN_PC10;

#endif /* AC79_VARIANT_XIAODU_PCB_PINS_H */
