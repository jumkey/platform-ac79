#ifndef AC79_CORE_PRINT_H
#define AC79_CORE_PRINT_H

#include "Printable.h"
#include "WString.h"
#include <stddef.h>
#include <stdint.h>

#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

/**
 * Standard Arduino Print base class supporting formatted primitives, String, and Printable.
 */
class Print {
private:
    int write_error = 0;
    size_t printNumber(unsigned long n, uint8_t base);
    size_t printFloat(double number, uint8_t digits);

protected:
    void setWriteError(int err = 1) { write_error = err; }

public:
    Print() = default;
    virtual ~Print() {}

    int getWriteError() const { return write_error; }
    void clearWriteError() { write_error = 0; }

    virtual size_t write(uint8_t) = 0;
    virtual size_t write(const uint8_t *buffer, size_t size);
    size_t write(const char *str) {
        if (str == nullptr) {
            return 0U;
        }
        return write(reinterpret_cast<const uint8_t *>(str), __builtin_strlen(str));
    }
    size_t write(const char *buffer, size_t size) {
        return write(reinterpret_cast<const uint8_t *>(buffer), size);
    }

    size_t print(const __FlashStringHelper *ifsh);
    size_t print(const String &s);
    size_t print(const char *str);
    size_t print(char c);
    size_t print(unsigned char b, int base = DEC);
    size_t print(int n, int base = DEC);
    size_t print(unsigned int n, int base = DEC);
    size_t print(long n, int base = DEC);
    size_t print(unsigned long n, int base = DEC);
    size_t print(double n, int digits = 2);
    size_t print(const Printable &x);

    size_t println(const __FlashStringHelper *ifsh);
    size_t println(const String &s);
    size_t println(const char *str);
    size_t println(char c);
    size_t println(unsigned char b, int base = DEC);
    size_t println(int n, int base = DEC);
    size_t println(unsigned int n, int base = DEC);
    size_t println(long n, int base = DEC);
    size_t println(unsigned long n, int base = DEC);
    size_t println(double n, int digits = 2);
    size_t println(const Printable &x);
    size_t println(void);

    int printf(const char *fmt, ...) __attribute__((format(printf, 2, 3)));

    virtual void flush() {}
};

#endif /* AC79_CORE_PRINT_H */
