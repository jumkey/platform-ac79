#ifndef AC79_CORE_STREAM_H
#define AC79_CORE_STREAM_H

#include "Print.h"

enum LookaheadMode {
    SKIP_ALL,
    SKIP_NONE,
    SKIP_WHITESPACE,
};

#define NO_IGNORE_CHAR '\x01'

/**
 * Standard Arduino Stream base class adding timed read, parsing, and String helpers.
 */
class Stream : public Print {
protected:
    unsigned long _timeout = 1000UL;
    unsigned long _startMillis = 0UL;

    int timedRead();
    int timedPeek();
    int peekNextDigit(LookaheadMode lookahead, bool detectDecimal);

public:
    Stream() = default;
    virtual ~Stream() {}

    virtual int available() = 0;
    virtual int read() = 0;
    virtual int peek() = 0;

    void setTimeout(unsigned long timeout) { _timeout = timeout; }
    unsigned long getTimeout(void) const { return _timeout; }

    bool find(const char *target);
    bool find(const uint8_t *target) { return find(reinterpret_cast<const char *>(target)); }
    bool find(const char *target, size_t length);
    bool find(const uint8_t *target, size_t length) { return find(reinterpret_cast<const char *>(target), length); }
    bool find(char target) { return find(&target, 1U); }

    bool findUntil(const char *target, const char *terminator);
    bool findUntil(const uint8_t *target, const char *terminator) {
        return findUntil(reinterpret_cast<const char *>(target), terminator);
    }
    bool findUntil(const char *target, size_t targetLen, const char *terminator, size_t termLen);

    long parseInt(LookaheadMode lookahead = SKIP_ALL, char ignore = NO_IGNORE_CHAR);
    float parseFloat(LookaheadMode lookahead = SKIP_ALL, char ignore = NO_IGNORE_CHAR);

    virtual size_t readBytes(char *buffer, size_t length);
    size_t readBytes(uint8_t *buffer, size_t length) {
        return readBytes(reinterpret_cast<char *>(buffer), length);
    }

    size_t readBytesUntil(char terminator, char *buffer, size_t length);
    size_t readBytesUntil(char terminator, uint8_t *buffer, size_t length) {
        return readBytesUntil(terminator, reinterpret_cast<char *>(buffer), length);
    }

    String readString();
    String readStringUntil(char terminator);
};

#endif /* AC79_CORE_STREAM_H */
