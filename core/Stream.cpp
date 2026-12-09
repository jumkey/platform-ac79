#include "Stream.h"
#include "Arduino.h"
#include <cctype>
#include <cstring>

int Stream::timedRead()
{
    _startMillis = millis();
    do {
        int c = read();
        if (c >= 0) {
            return c;
        }
        delay(1);
    } while ((millis() - _startMillis) < _timeout);
    return -1;
}

int Stream::timedPeek()
{
    _startMillis = millis();
    do {
        int c = peek();
        if (c >= 0) {
            return c;
        }
        delay(1);
    } while ((millis() - _startMillis) < _timeout);
    return -1;
}

int Stream::peekNextDigit(LookaheadMode lookahead, bool detectDecimal)
{
    for (;;) {
        int c = timedPeek();
        if (c < 0 || c == '-' || (c >= '0' && c <= '9') || (detectDecimal && c == '.')) {
            return c;
        }
        switch (lookahead) {
        case SKIP_NONE:
            return -1;
        case SKIP_WHITESPACE:
            if (!std::isspace(c)) {
                return -1;
            }
            break;
        case SKIP_ALL:
            break;
        }
        (void)read();
    }
}

bool Stream::find(const char *target)
{
    return findUntil(target, std::strlen(target), nullptr, 0U);
}

bool Stream::find(const char *target, size_t length)
{
    return findUntil(target, length, nullptr, 0U);
}

bool Stream::findUntil(const char *target, const char *terminator)
{
    return findUntil(target, std::strlen(target), terminator,
                     (terminator != nullptr) ? std::strlen(terminator) : 0U);
}

bool Stream::findUntil(const char *target, size_t targetLen, const char *terminator, size_t termLen)
{
    if (targetLen == 0U) {
        return true;
    }
    size_t idx = 0U;
    size_t tidx = 0U;
    for (;;) {
        int c = timedRead();
        if (c < 0) {
            return false;
        }
        if (c == (unsigned char)target[idx]) {
            if (++idx >= targetLen) {
                return true;
            }
        } else {
            idx = (c == (unsigned char)target[0]) ? 1U : 0U;
        }
        if (termLen > 0U && terminator != nullptr) {
            if (c == (unsigned char)terminator[tidx]) {
                if (++tidx >= termLen) {
                    return false;
                }
            } else {
                tidx = (c == (unsigned char)terminator[0]) ? 1U : 0U;
            }
        }
    }
}

long Stream::parseInt(LookaheadMode lookahead, char ignore)
{
    bool isNegative = false;
    long value = 0L;
    int c = peekNextDigit(lookahead, false);
    if (c < 0) {
        return 0L;
    }
    do {
        if (c == ignore) {
            ;
        } else if (c == '-') {
            isNegative = true;
        } else if (c >= '0' && c <= '9') {
            value = value * 10L + (c - '0');
        }
        (void)read();
        c = timedPeek();
    } while ((c >= '0' && c <= '9') || c == ignore);
    return isNegative ? -value : value;
}

float Stream::parseFloat(LookaheadMode lookahead, char ignore)
{
    bool isNegative = false;
    bool isFraction = false;
    long value = 0L;
    float fraction = 1.0f;
    int c = peekNextDigit(lookahead, true);
    if (c < 0) {
        return 0.0f;
    }
    do {
        if (c == ignore) {
            ;
        } else if (c == '-') {
            isNegative = true;
        } else if (c == '.') {
            isFraction = true;
        } else if (c >= '0' && c <= '9') {
            value = value * 10L + (c - '0');
            if (isFraction) {
                fraction *= 0.1f;
            }
        }
        (void)read();
        c = timedPeek();
    } while ((c >= '0' && c <= '9') || (c == '.' && !isFraction) || c == ignore);
    float res = (float)value * fraction;
    return isNegative ? -res : res;
}

size_t Stream::readBytes(char *buffer, size_t length)
{
    size_t count = 0U;
    while (count < length) {
        int c = timedRead();
        if (c < 0) {
            break;
        }
        *buffer++ = (char)c;
        count++;
    }
    return count;
}

size_t Stream::readBytesUntil(char terminator, char *buffer, size_t length)
{
    if (length < 1U) {
        return 0U;
    }
    size_t index = 0U;
    while (index < length) {
        int c = timedRead();
        if (c < 0 || c == (unsigned char)terminator) {
            break;
        }
        *buffer++ = (char)c;
        index++;
    }
    return index;
}

String Stream::readString()
{
    String ret;
    int c = timedRead();
    while (c >= 0) {
        ret += (char)c;
        c = timedRead();
    }
    return ret;
}

String Stream::readStringUntil(char terminator)
{
    String ret;
    int c = timedRead();
    while (c >= 0 && c != (unsigned char)terminator) {
        ret += (char)c;
        c = timedRead();
    }
    return ret;
}
