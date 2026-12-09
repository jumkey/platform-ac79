#include "WString.h"
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern "C" int snprintf(char *buf, size_t size, const char *fmt, ...);

static void format_uint(unsigned long v, unsigned char base, char *out, size_t out_cap)
{
    if (base < 2U || base > 36U) {
        base = 10U;
    }
    char tmp[36];
    size_t n = 0U;
    do {
        unsigned long rem = v % base;
        tmp[n++] = (rem < 10UL) ? (char)('0' + rem) : (char)('A' + (rem - 10UL));
        v /= base;
    } while (v != 0UL && n < sizeof(tmp));

    size_t i = 0U;
    while (n > 0U && i + 1U < out_cap) {
        out[i++] = tmp[--n];
    }
    out[i] = '\0';
}

static void format_int(long v, unsigned char base, char *out, size_t out_cap)
{
    if (base == 10U && v < 0L) {
        if (out_cap > 1U) {
            out[0] = '-';
            unsigned long uv = (unsigned long)(-(v + 1L)) + 1UL;
            format_uint(uv, base, out + 1, out_cap - 1U);
        } else if (out_cap > 0U) {
            out[0] = '\0';
        }
        return;
    }
    format_uint((unsigned long)v, base, out, out_cap);
}

static void format_double(double number, unsigned char digits, char *out, size_t out_cap)
{
    if (out_cap == 0U) {
        return;
    }
    if (std::isnan(number)) {
        std::strncpy(out, "nan", out_cap - 1U);
        out[out_cap - 1U] = '\0';
        return;
    }
    if (std::isinf(number)) {
        std::strncpy(out, (number < 0.0) ? "-inf" : "inf", out_cap - 1U);
        out[out_cap - 1U] = '\0';
        return;
    }

    size_t pos = 0U;
    if (number < 0.0) {
        if (pos + 1U < out_cap) {
            out[pos++] = '-';
        }
        number = -number;
    }

    double rounding = 0.5;
    for (unsigned char i = 0U; i < digits; ++i) {
        rounding /= 10.0;
    }
    number += rounding;

    unsigned long int_part = (unsigned long)number;
    double remainder = number - (double)int_part;

    char int_buf[24];
    format_uint(int_part, 10U, int_buf, sizeof(int_buf));
    for (size_t i = 0U; int_buf[i] != '\0' && pos + 1U < out_cap; ++i) {
        out[pos++] = int_buf[i];
    }

    if (digits > 0U && pos + 1U < out_cap) {
        out[pos++] = '.';
        for (unsigned char i = 0U; i < digits && pos + 1U < out_cap; ++i) {
            remainder *= 10.0;
            int d = (int)remainder;
            if (d < 0) d = 0;
            if (d > 9) d = 9;
            out[pos++] = (char)('0' + d);
            remainder -= d;
        }
    }
    out[pos] = '\0';
}

void String::init(void)
{
    buffer = nullptr;
    capacity = 0U;
    len = 0U;
}

void String::invalidate(void)
{
    if (buffer != nullptr) {
        std::free(buffer);
    }
    buffer = nullptr;
    capacity = 0U;
    len = 0U;
}

unsigned char String::changeBuffer(unsigned int maxStrLen)
{
    char *newbuf = static_cast<char *>(std::realloc(buffer, (size_t)maxStrLen + 1U));
    if (newbuf != nullptr) {
        buffer = newbuf;
        capacity = maxStrLen;
        return 1U;
    }
    return 0U;
}

unsigned char String::reserve(unsigned int size)
{
    if (buffer != nullptr && capacity >= size) {
        return 1U;
    }
    if (changeBuffer(size)) {
        if (len == 0U) {
            buffer[0] = '\0';
        }
        return 1U;
    }
    return 0U;
}

String &String::copy(const char *cstr, unsigned int length)
{
    if (!reserve(length)) {
        invalidate();
        return *this;
    }
    len = length;
    if (length > 0U) {
        std::memcpy(buffer, cstr, length);
    }
    buffer[len] = '\0';
    return *this;
}

void String::move(String &rhs) noexcept
{
    if (buffer != nullptr) {
        if (rhs.buffer != nullptr && capacity >= rhs.len) {
            std::memcpy(buffer, rhs.buffer, rhs.len + 1U);
            len = rhs.len;
            rhs.invalidate();
            return;
        }
        std::free(buffer);
    }
    buffer = rhs.buffer;
    capacity = rhs.capacity;
    len = rhs.len;
    rhs.buffer = nullptr;
    rhs.capacity = 0U;
    rhs.len = 0U;
}

String::String(const char *cstr)
{
    init();
    if (cstr != nullptr) {
        copy(cstr, (unsigned int)std::strlen(cstr));
    }
}

String::String(const String &value)
{
    init();
    *this = value;
}

String::String(const __FlashStringHelper *pstr)
{
    init();
    *this = pstr;
}

String::String(String &&rval) noexcept
{
    init();
    move(rval);
}

String::String(StringSumHelper &&rval) noexcept
{
    init();
    move(rval);
}

String::String(char c)
{
    init();
    char buf[2] = { c, '\0' };
    copy(buf, 1U);
}

String::String(unsigned char value, unsigned char base)
{
    init();
    char buf[12];
    format_uint((unsigned long)value, base, buf, sizeof(buf));
    *this = buf;
}

String::String(int value, unsigned char base)
{
    init();
    char buf[36];
    format_int((long)value, base, buf, sizeof(buf));
    *this = buf;
}

String::String(unsigned int value, unsigned char base)
{
    init();
    char buf[36];
    format_uint((unsigned long)value, base, buf, sizeof(buf));
    *this = buf;
}

String::String(long value, unsigned char base)
{
    init();
    char buf[36];
    format_int(value, base, buf, sizeof(buf));
    *this = buf;
}

String::String(unsigned long value, unsigned char base)
{
    init();
    char buf[36];
    format_uint(value, base, buf, sizeof(buf));
    *this = buf;
}

String::String(float value, unsigned char decimalPlaces)
{
    init();
    char buf[40];
    format_double((double)value, decimalPlaces, buf, sizeof(buf));
    *this = buf;
}

String::String(double value, unsigned char decimalPlaces)
{
    init();
    char buf[40];
    format_double(value, decimalPlaces, buf, sizeof(buf));
    *this = buf;
}

String::~String()
{
    invalidate();
}

void String::clear(void)
{
    len = 0U;
    if (buffer != nullptr) {
        buffer[0] = '\0';
    }
}

String &String::operator=(const String &rhs)
{
    if (this == &rhs) {
        return *this;
    }
    if (rhs.buffer != nullptr) {
        copy(rhs.buffer, rhs.len);
    } else {
        invalidate();
    }
    return *this;
}

String &String::operator=(const char *cstr)
{
    if (cstr != nullptr) {
        copy(cstr, (unsigned int)std::strlen(cstr));
    } else {
        invalidate();
    }
    return *this;
}

String &String::operator=(const __FlashStringHelper *pstr)
{
    return (*this = reinterpret_cast<const char *>(pstr));
}

String &String::operator=(String &&rval) noexcept
{
    if (this != &rval) {
        move(rval);
    }
    return *this;
}

String &String::operator=(StringSumHelper &&rval) noexcept
{
    if (this != &rval) {
        move(rval);
    }
    return *this;
}

unsigned char String::concat(const char *cstr, unsigned int length)
{
    unsigned int newlen = len + length;
    if (cstr == nullptr) {
        return 0U;
    }
    if (length == 0U) {
        return 1U;
    }
    if (!reserve(newlen)) {
        return 0U;
    }
    std::memcpy(buffer + len, cstr, length);
    len = newlen;
    buffer[len] = '\0';
    return 1U;
}

unsigned char String::concat(const String &s)
{
    return concat(s.buffer, s.len);
}

unsigned char String::concat(const char *cstr)
{
    if (cstr == nullptr) {
        return 0U;
    }
    return concat(cstr, (unsigned int)std::strlen(cstr));
}

unsigned char String::concat(const __FlashStringHelper *str)
{
    return concat(reinterpret_cast<const char *>(str));
}

unsigned char String::concat(char c)
{
    return concat(&c, 1U);
}

unsigned char String::concat(unsigned char num)
{
    char buf[8];
    format_uint((unsigned long)num, 10U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

unsigned char String::concat(int num)
{
    char buf[16];
    format_int((long)num, 10U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

unsigned char String::concat(unsigned int num)
{
    char buf[16];
    format_uint((unsigned long)num, 10U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

unsigned char String::concat(long num)
{
    char buf[24];
    format_int(num, 10U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

unsigned char String::concat(unsigned long num)
{
    char buf[24];
    format_uint(num, 10U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

unsigned char String::concat(float num)
{
    char buf[36];
    format_double((double)num, 2U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

unsigned char String::concat(double num)
{
    char buf[36];
    format_double(num, 2U, buf, sizeof(buf));
    return concat(buf, (unsigned int)std::strlen(buf));
}

StringSumHelper &operator+(const StringSumHelper &lhs, const String &rhs)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(rhs.buffer, rhs.len)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, const char *cstr)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (cstr == nullptr || !a.concat(cstr, (unsigned int)std::strlen(cstr))) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, char c)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(c)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, unsigned char num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, int num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, unsigned int num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, long num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, unsigned long num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, float num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, double num)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(num)) {
        a.invalidate();
    }
    return a;
}

StringSumHelper &operator+(const StringSumHelper &lhs, const __FlashStringHelper *rhs)
{
    StringSumHelper &a = const_cast<StringSumHelper &>(lhs);
    if (!a.concat(rhs)) {
        a.invalidate();
    }
    return a;
}

int String::compareTo(const String &s) const
{
    if (buffer == nullptr || s.buffer == nullptr) {
        if (s.buffer != nullptr && s.len > 0U) return -(int)(unsigned char)s.buffer[0];
        if (buffer != nullptr && len > 0U) return (int)(unsigned char)buffer[0];
        return 0;
    }
    return std::strcmp(buffer, s.buffer);
}

unsigned char String::equals(const String &s2) const
{
    return (len == s2.len && compareTo(s2) == 0) ? 1U : 0U;
}

unsigned char String::equals(const char *cstr) const
{
    if (len == 0U) {
        return (cstr == nullptr || *cstr == '\0') ? 1U : 0U;
    }
    if (cstr == nullptr) {
        return 0U;
    }
    return (std::strcmp(buffer, cstr) == 0) ? 1U : 0U;
}

unsigned char String::operator<(const String &rhs) const { return (compareTo(rhs) < 0) ? 1U : 0U; }
unsigned char String::operator>(const String &rhs) const { return (compareTo(rhs) > 0) ? 1U : 0U; }
unsigned char String::operator<=(const String &rhs) const { return (compareTo(rhs) <= 0) ? 1U : 0U; }
unsigned char String::operator>=(const String &rhs) const { return (compareTo(rhs) >= 0) ? 1U : 0U; }

unsigned char String::equalsIgnoreCase(const String &s2) const
{
    if (this == &s2) return 1U;
    if (len != s2.len) return 0U;
    if (len == 0U) return 1U;
    const char *p1 = buffer;
    const char *p2 = s2.buffer;
    while (*p1 != '\0') {
        if (std::tolower((unsigned char)*p1++) != std::tolower((unsigned char)*p2++)) {
            return 0U;
        }
    }
    return 1U;
}

unsigned char String::startsWith(const String &s2) const
{
    return startsWith(s2, 0U);
}

unsigned char String::startsWith(const String &s2, unsigned int offset) const
{
    if (offset > len || len - offset < s2.len || buffer == nullptr || s2.buffer == nullptr) {
        return 0U;
    }
    return (std::strncmp(buffer + offset, s2.buffer, s2.len) == 0) ? 1U : 0U;
}

unsigned char String::endsWith(const String &s2) const
{
    if (len < s2.len || buffer == nullptr || s2.buffer == nullptr) {
        return 0U;
    }
    return (std::strcmp(buffer + (len - s2.len), s2.buffer) == 0) ? 1U : 0U;
}

char String::charAt(unsigned int loc) const
{
    return operator[](loc);
}

void String::setCharAt(unsigned int loc, char c)
{
    if (loc < len && buffer != nullptr) {
        buffer[loc] = c;
    }
}

char &String::operator[](unsigned int index)
{
    static char dummy_writable_char;
    if (index >= len || buffer == nullptr) {
        dummy_writable_char = '\0';
        return dummy_writable_char;
    }
    return buffer[index];
}

char String::operator[](unsigned int index) const
{
    if (index >= len || buffer == nullptr) {
        return '\0';
    }
    return buffer[index];
}

void String::getBytes(unsigned char *buf, unsigned int bufsize, unsigned int index) const
{
    if (bufsize == 0U || buf == nullptr) {
        return;
    }
    if (index >= len || buffer == nullptr) {
        buf[0] = '\0';
        return;
    }
    unsigned int n = bufsize - 1U;
    if (n > len - index) {
        n = len - index;
    }
    std::memcpy(buf, buffer + index, n);
    buf[n] = '\0';
}

int String::indexOf(char ch) const { return indexOf(ch, 0U); }

int String::indexOf(char ch, unsigned int fromIndex) const
{
    if (fromIndex >= len || buffer == nullptr) return -1;
    const char *temp = std::strchr(buffer + fromIndex, ch);
    return (temp != nullptr) ? (int)(temp - buffer) : -1;
}

int String::indexOf(const String &s2) const { return indexOf(s2, 0U); }

int String::indexOf(const String &s2, unsigned int fromIndex) const
{
    if (fromIndex >= len || buffer == nullptr || s2.buffer == nullptr) return -1;
    const char *found = std::strstr(buffer + fromIndex, s2.buffer);
    return (found != nullptr) ? (int)(found - buffer) : -1;
}

int String::lastIndexOf(char ch) const
{
    return (len > 0U) ? lastIndexOf(ch, len - 1U) : -1;
}

int String::lastIndexOf(char ch, unsigned int fromIndex) const
{
    if (fromIndex >= len || buffer == nullptr) return -1;
    char tempchar = buffer[fromIndex + 1U];
    buffer[fromIndex + 1U] = '\0';
    const char *temp = std::strrchr(buffer, ch);
    buffer[fromIndex + 1U] = tempchar;
    return (temp != nullptr) ? (int)(temp - buffer) : -1;
}

int String::lastIndexOf(const String &s2) const
{
    return (len >= s2.len) ? lastIndexOf(s2, len - s2.len) : -1;
}

int String::lastIndexOf(const String &s2, unsigned int fromIndex) const
{
    if (s2.len == 0U || len == 0U || s2.len > len || buffer == nullptr || s2.buffer == nullptr) {
        return -1;
    }
    if (fromIndex >= len) {
        fromIndex = len - 1U;
    }
    int found = -1;
    for (char *p = buffer; p <= buffer + fromIndex; ++p) {
        p = std::strstr(p, s2.buffer);
        if (p == nullptr) break;
        if ((unsigned int)(p - buffer) <= fromIndex) {
            found = (int)(p - buffer);
        }
    }
    return found;
}

String String::substring(unsigned int left, unsigned int right) const
{
    if (left > right) {
        unsigned int tmp = right;
        right = left;
        left = tmp;
    }
    String out;
    if (left >= len || buffer == nullptr) {
        return out;
    }
    if (right > len) {
        right = len;
    }
    out.copy(buffer + left, right - left);
    return out;
}

void String::replace(char find, char repl)
{
    if (buffer == nullptr) return;
    for (unsigned int i = 0U; i < len; ++i) {
        if (buffer[i] == find) {
            buffer[i] = repl;
        }
    }
}

void String::replace(const String &find, const String &repl)
{
    if (len == 0U || find.len == 0U || buffer == nullptr || find.buffer == nullptr) {
        return;
    }
    int diff = (int)repl.len - (int)find.len;
    unsigned int readFrom = 0U;
    int foundAt;
    if (diff == 0) {
        while ((foundAt = indexOf(find, readFrom)) >= 0) {
            std::memcpy(buffer + foundAt, repl.c_str(), repl.len);
            readFrom = (unsigned int)foundAt + repl.len;
        }
        return;
    }
    String out;
    while ((foundAt = indexOf(find, readFrom)) >= 0) {
        out.concat(buffer + readFrom, (unsigned int)foundAt - readFrom);
        out.concat(repl);
        readFrom = (unsigned int)foundAt + find.len;
    }
    out.concat(buffer + readFrom, len - readFrom);
    *this = out;
}

void String::remove(unsigned int index)
{
    remove(index, (unsigned int)-1);
}

void String::remove(unsigned int index, unsigned int count)
{
    if (index >= len || buffer == nullptr) return;
    if (count > len - index) {
        count = len - index;
    }
    std::memmove(buffer + index, buffer + index + count, (len - index - count) + 1U);
    len -= count;
}

void String::toLowerCase(void)
{
    if (buffer == nullptr) return;
    for (unsigned int i = 0U; i < len; ++i) {
        buffer[i] = (char)std::tolower((unsigned char)buffer[i]);
    }
}

void String::toUpperCase(void)
{
    if (buffer == nullptr) return;
    for (unsigned int i = 0U; i < len; ++i) {
        buffer[i] = (char)std::toupper((unsigned char)buffer[i]);
    }
}

void String::trim(void)
{
    if (buffer == nullptr || len == 0U) return;
    char *b = buffer;
    while (*b != '\0' && std::isspace((unsigned char)*b)) {
        ++b;
    }
    char *e = buffer + len - 1U;
    while (e >= b && std::isspace((unsigned char)*e)) {
        --e;
    }
    unsigned int newlen = (e >= b) ? (unsigned int)(e - b + 1) : 0U;
    if (newlen > 0U && b != buffer) {
        std::memmove(buffer, b, newlen);
    }
    len = newlen;
    buffer[len] = '\0';
}

long String::toInt(void) const
{
    return (buffer != nullptr) ? std::atol(buffer) : 0L;
}

float String::toFloat(void) const
{
    return (float)toDouble();
}

double String::toDouble(void) const
{
    return (buffer != nullptr) ? std::strtod(buffer, nullptr) : 0.0;
}
