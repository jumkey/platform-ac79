#ifndef AC79_SCSI_TRANSPORT_H
#define AC79_SCSI_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JL_USB_VID 0x4C4AU

typedef enum {
    SCSI_DIR_NONE = 0,
    SCSI_DIR_IN   = 1, /* Device -> Host */
    SCSI_DIR_OUT  = 2  /* Host -> Device */
} scsi_dir_t;

typedef struct {
    char     path[128];
    char     vendor[9];
    char     product[17];
    char     rev[5];
    uint16_t vid;
    uint16_t pid;
} scsi_dev_info_t;

typedef struct scsi_dev scsi_dev_t;

/* Scan for JieLi Mask ROM / UBOOT SCSI devices. Returns count found (<= max_count), or < 0 on error. */
int scsi_scan_jl(scsi_dev_info_t *out, int max_count);

/* Open a specific device path/specifier, or NULL to auto-select the first JieLi device. */
scsi_dev_t *scsi_open(const char *target);

/* Execute a raw 6..16-byte SCSI CDB. Returns 0 on transport success (check *status_out for SCSI status), < 0 on error. */
int scsi_exec(scsi_dev_t *dev,
              const uint8_t *cdb, size_t cdb_len,
              void *buf, size_t len,
              scsi_dir_t dir,
              uint32_t timeout_ms,
              uint8_t *status_out);

/* Close and release the device handle. */
void scsi_close(scsi_dev_t *dev);

/* Helper: run standard 6-byte SCSI INQUIRY (0x12) and parse vendor/product/rev strings. */
int scsi_inquiry(scsi_dev_t *dev, uint8_t raw36[36],
                 char vendor[9], char product[17], char rev[5]);

/* Helper: returns non-zero if INQUIRY vendor/product looks like a JieLi Mask ROM / UBOOT device. */
int scsi_is_jl_inquiry(const char *vendor, const char *product);

#ifdef __cplusplus
}
#endif

#endif /* AC79_SCSI_TRANSPORT_H */
