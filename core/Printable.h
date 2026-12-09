#ifndef AC79_CORE_PRINTABLE_H
#define AC79_CORE_PRINTABLE_H

#include <stddef.h>

class Print;

/**
 * Interface for objects that can serialize themselves to any Print destination.
 */
class Printable {
public:
    virtual size_t printTo(Print &p) const = 0;
    virtual ~Printable() {}
};

#endif /* AC79_CORE_PRINTABLE_H */
