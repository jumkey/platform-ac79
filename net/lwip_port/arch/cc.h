#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>

extern int printf(const char *fmt, ...);
extern void board_puts(const char *s);
extern void abort(void);
extern uint32_t osal_rand32(void);

#define BYTE_ORDER                  LITTLE_ENDIAN

#define LWIP_NO_INTTYPES_H          1
#define U16_F                       "u"
#define S16_F                       "d"
#define X16_F                       "x"
#define U32_F                       "u"
#define S32_F                       "d"
#define X32_F                       "x"
#define SZT_F                       "u"

#define LWIP_CHKSUM_ALGORITHM       2
#define LWIP_RAND()                 ((u32_t)osal_rand32())

#define PACK_STRUCT_BEGIN
#define PACK_STRUCT_STRUCT          __attribute__((packed))
#define PACK_STRUCT_END
#define PACK_STRUCT_FIELD(x)        x

#define LWIP_PLATFORM_DIAG(x)       do { printf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x)     do { \
    printf("[LWIP ASSERT] %s (%s:%d)\n", (x), __FILE__, __LINE__); \
    abort(); \
} while (0)

#endif /* LWIP_ARCH_CC_H */
