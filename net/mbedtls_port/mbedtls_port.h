#ifndef AC79_MBEDTLS_PORT_H
#define AC79_MBEDTLS_PORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ac79_random_bytes(uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* AC79_MBEDTLS_PORT_H */
