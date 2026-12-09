#include "mbedtls/md.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*---------------------------------------------------------------------------
 * HMAC-SHA256 adapter for wl_wifi.a / wpasupplicant.a backed by upstream
 * open-source mbedTLS (net/mbedtls/library/md.c + sha256.c).
 *---------------------------------------------------------------------------*/

__attribute__((weak)) void hmac_sha256(const uint8_t *key, size_t key_len,
                                       const uint8_t *data, size_t data_len,
                                       uint8_t *mac)
{
    if (mac == NULL) {
        return;
    }

    static const uint8_t kEmpty = 0U;
    const uint8_t *k = (key != NULL) ? key : &kEmpty;
    const uint8_t *d = (data != NULL) ? data : &kEmpty;

    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (info == NULL || mbedtls_md_hmac(info, k, key_len, d, data_len, mac) != 0) {
        memset(mac, 0, 32U);
    }
}
