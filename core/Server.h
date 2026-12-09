#ifndef AC79_CORE_SERVER_H
#define AC79_CORE_SERVER_H

#include "Print.h"

/**
 * Abstract Arduino network Server base class.
 */
class Server : public Print {
public:
    virtual ~Server() {}
    virtual void begin() = 0;
};

#endif /* AC79_CORE_SERVER_H */
