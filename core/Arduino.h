#ifndef AC79_ARDUINO_H
#define AC79_ARDUINO_H

#include <stddef.h>
#include <stdint.h>

#ifndef ARDUINO
#define ARDUINO        100
#endif
#ifndef F_CPU
#define F_CPU          320000000UL
#endif
#define HIGH           1U
#define LOW            0U
#define INPUT          0U
#define OUTPUT         1U
#define INPUT_PULLUP   2U
#define INPUT_PULLDOWN 3U

#define CHANGE         1U
#define FALLING        2U
#define RISING         3U

#define LSBFIRST       0U
#define MSBFIRST       1U

#define digitalPinToInterrupt(p) ((int)(p))

#define PROGMEM
#define PGM_P const char *
#define PSTR(s) (s)
#define pgm_read_byte(addr)   (*(const uint8_t *)(addr))
#define pgm_read_word(addr)   (*(const uint16_t *)(addr))
#define pgm_read_dword(addr)  (*(const uint32_t *)(addr))
#define pgm_read_float(addr)  (*(const float *)(addr))
#define pgm_read_ptr(addr)    (*(const void * const *)(addr))
#define strlen_P(s)           strlen(s)
#define strcmp_P(a, b)        strcmp((a), (b))
#define strncmp_P(a, b, n)    strncmp((a), (b), (n))
#define strcpy_P(dst, src)    strcpy((dst), (src))
#define strncpy_P(dst, src, n) strncpy((dst), (src), (n))
#define memcpy_P(dst, src, n) memcpy((dst), (src), (n))

#define PI          3.14159265358979323846
#define HALF_PI     1.57079632679489661923
#define TWO_PI      6.28318530717958647693
#define DEG_TO_RAD  0.01745329251994329577
#define RAD_TO_DEG  57.2957795130823208768

#define lowByte(w)              ((uint8_t)((w) & 0xffU))
#define highByte(w)             ((uint8_t)((w) >> 8))
#define bitRead(value, bit)     (((value) >> (bit)) & 0x01U)
#define bitSet(value, bit)      ((value) |= (1UL << (bit)))
#define bitClear(value, bit)    ((value) &= ~(1UL << (bit)))
#define bitWrite(value, bit, b) ((b) ? bitSet(value, bit) : bitClear(value, bit))
#define bit(b)                  (1UL << (b))

typedef uint8_t boolean;
typedef uint8_t byte;

#ifdef __cplusplus
template <typename T>
inline T constrain(T amt, T low, T high)
{
    return (amt < low) ? low : ((amt > high) ? high : amt);
}

inline long map(long x, long in_min, long in_max, long out_min, long out_max)
{
    return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}
#endif

/* Board-level pin mapping from platform/ac79/variants/<board>/pins_arduino.h */
#include "pins_arduino.h"

uint32_t millis(void);
uint32_t micros(void);
void delay(uint32_t ms);
void delayMicroseconds(uint32_t us);
void yield(void);

void pinMode(uint16_t pin, uint8_t mode);
void digitalWrite(uint16_t pin, uint8_t val);
int digitalRead(uint16_t pin);

int analogRead(uint16_t pin);
void analogReadResolution(uint8_t bits);
void analogWrite(uint16_t pin, int value);
void analogWriteResolution(uint8_t bits);
void analogWriteFrequency(uint32_t freq_hz);

void attachInterrupt(int interruptNum, void (*userFunc)(void), int mode);
void attachInterruptArg(int interruptNum, void (*userFunc)(void *), void *arg, int mode);
void detachInterrupt(int interruptNum);

void setup(void);
void loop(void);

#ifdef __cplusplus
#include "Printable.h"
#include "WString.h"
#include "Print.h"
#include "Stream.h"
#include "IPAddress.h"
#include "Client.h"
#include "Server.h"
#include "Udp.h"
#include "Serial.h"
#include "HardwareSerial.h"
#include "BLE.h"
#include "WiFi.h"
#include "WiFiClientSecure.h"
#include "HTTPClient.h"
#include "WebServer.h"
#include "SNTP.h"
#include "Preferences.h"
#include "Audio.h"
#include "Mic.h"
#include "Button.h"
#endif

#endif /* AC79_ARDUINO_H */
