#include "Print.h"
#include <cstdarg>
#include <cmath>
#include <cstdio>

size_t Print::write(const uint8_t *buffer, size_t size)
{
    size_t n = 0U;
    while (size--) {
        if (write(*buffer++) != 0U) {
            n++;
        } else {
            break;
        }
    }
    return n;
}

size_t Print::print(const __FlashStringHelper *ifsh)
{
    return print(reinterpret_cast<const char *>(ifsh));
}

size_t Print::print(const String &s)
{
    return write(s.c_str(), s.length());
}

size_t Print::print(const char *str)
{
    return write(str);
}

size_t Print::print(char c)
{
    return write((uint8_t)c);
}

size_t Print::print(unsigned char b, int base)
{
    return print((unsigned long)b, base);
}

size_t Print::print(int n, int base)
{
    return print((long)n, base);
}

size_t Print::print(unsigned int n, int base)
{
    return print((unsigned long)n, base);
}

size_t Print::print(long n, int base)
{
    if (base == 0) {
        return write((uint8_t)n);
    }
    if (base == 10 && n < 0L) {
        size_t t = print('-');
        unsigned long un = (unsigned long)(-(n + 1L)) + 1UL;
        return printNumber(un, 10U) + t;
    }
    return printNumber((unsigned long)n, (uint8_t)base);
}

size_t Print::print(unsigned long n, int base)
{
    if (base == 0) {
        return write((uint8_t)n);
    }
    return printNumber(n, (uint8_t)base);
}

size_t Print::print(double n, int digits)
{
    return printFloat(n, (digits < 0) ? 0U : (uint8_t)digits);
}

size_t Print::print(const Printable &x)
{
    return x.printTo(*this);
}

size_t Print::println(void)
{
    return write('\n');
}

size_t Print::println(const __FlashStringHelper *ifsh)
{
    size_t n = print(ifsh);
    n += println();
    return n;
}

size_t Print::println(const String &s)
{
    size_t n = print(s);
    n += println();
    return n;
}

size_t Print::println(const char *c)
{
    size_t n = print(c);
    n += println();
    return n;
}

size_t Print::println(char c)
{
    size_t n = print(c);
    n += println();
    return n;
}

size_t Print::println(unsigned char b, int base)
{
    size_t n = print(b, base);
    n += println();
    return n;
}

size_t Print::println(int num, int base)
{
    size_t n = print(num, base);
    n += println();
    return n;
}

size_t Print::println(unsigned int num, int base)
{
    size_t n = print(num, base);
    n += println();
    return n;
}

size_t Print::println(long num, int base)
{
    size_t n = print(num, base);
    n += println();
    return n;
}

size_t Print::println(unsigned long num, int base)
{
    size_t n = print(num, base);
    n += println();
    return n;
}

size_t Print::println(double num, int digits)
{
    size_t n = print(num, digits);
    n += println();
    return n;
}

size_t Print::println(const Printable &x)
{
    size_t n = print(x);
    n += println();
    return n;
}

int Print::printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int len = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (len > 0) {
        size_t out_len = ((size_t)len < sizeof(buf)) ? (size_t)len : (sizeof(buf) - 1U);
        write(reinterpret_cast<const uint8_t *>(buf), out_len);
    }
    return len;
}

size_t Print::printNumber(unsigned long n, uint8_t base)
{
    char buf[8 * sizeof(long) + 1];
    char *str = &buf[sizeof(buf) - 1];
    *str = '\0';

    if (base < 2U) {
        base = 10U;
    }
    do {
        char c = (char)(n % base);
        n /= base;
        *--str = (c < 10) ? (char)(c + '0') : (char)(c + 'A' - 10);
    } while (n != 0UL);

    return write(str);
}

size_t Print::printFloat(double number, uint8_t digits)
{
    size_t n = 0U;
    if (std::isnan(number)) return print("nan");
    if (std::isinf(number)) return print("inf");
    if (number > 4294967040.0 || number < -4294967040.0) return print("ovf");

    if (number < 0.0) {
        n += print('-');
        number = -number;
    }

    double rounding = 0.5;
    for (uint8_t i = 0U; i < digits; ++i) {
        rounding /= 10.0;
    }
    number += rounding;

    unsigned long int_part = (unsigned long)number;
    double remainder = number - (double)int_part;
    n += print(int_part);

    if (digits > 0U) {
        n += print('.');
    }
    while (digits-- > 0U) {
        remainder *= 10.0;
        unsigned int toPrint = (unsigned int)remainder;
        n += print(toPrint);
        remainder -= toPrint;
    }
    return n;
}
