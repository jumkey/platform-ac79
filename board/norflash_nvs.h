#ifndef AC79_NORFLASH_NVS_H
#define AC79_NORFLASH_NVS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Dedicated safe storage regions near the end of 8 MiB SPI NOR Flash:
 *   0x000000 .. 0x006000 : Bootloader (protected)
 *   0x006000 .. 0x346000 : Bank 1 stock firmware (untouched)
 *   0x346000 .. 0x780000 : Bank 2 custom firmware (~4.22 MiB)
 *   0x780000 .. 0x7F0000 : LittleFS filesystem (448 KiB = 112 x 4 KiB sectors)
 *   0x7F0000 .. 0x7FE000 : NVS / Preferences (56 KiB = 14 x 4 KiB sectors)
 *   0x7FE000 .. 0x800000 : Reserved / key_mac / chip config (untouched)
 */
#define NORFLASH_FS_BASE         0x00780000UL
#define NORFLASH_FS_SIZE         0x00070000UL
#define NORFLASH_FS_SECTOR_SIZE  4096U

#define NORFLASH_NVS_BASE        0x007F0000UL
#define NORFLASH_NVS_SIZE        0x0000E000UL
#define NORFLASH_NVS_SECTOR_SIZE 4096U

#define NORFLASH_RESERVED_BASE   0x007FE000UL
#define NORFLASH_RESERVED_SIZE   0x00002000UL

int norflash_nvs_read(uint32_t offset, void *buf, size_t len);
int norflash_nvs_erase_sector(uint32_t offset);
int norflash_nvs_write(uint32_t offset, const void *buf, size_t len);

int norflash_fs_read(uint32_t offset, void *buf, size_t len);
int norflash_fs_erase_sector(uint32_t offset);
int norflash_fs_write(uint32_t offset, const void *buf, size_t len);

/* Read-only access to the factory reserved region (0x7FE000..0x800000) and SPI NOR 16B UID (0x4B). */
int norflash_read_reserved(uint32_t offset, void *buf, size_t len);
int norflash_read_uid(uint8_t uid[16]);

#ifdef __cplusplus
}
#endif

#endif /* AC79_NORFLASH_NVS_H */
