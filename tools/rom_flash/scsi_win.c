#ifdef _WIN32

#include "scsi_transport.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct scsi_dev {
    HANDLE handle;
};

typedef struct {
    SCSI_PASS_THROUGH_DIRECT sptd;
    uint8_t                  sense[32];
} sptd_with_sense_t;

static scsi_dev_t *open_win_path(const char *path)
{
    HANDLE h = CreateFileA(
        path,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0,
        NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return NULL;
    }
    struct scsi_dev *d = (struct scsi_dev *)calloc(1, sizeof(*d));
    if (!d) {
        CloseHandle(h);
        return NULL;
    }
    d->handle = h;
    return d;
}

int scsi_scan_jl(scsi_dev_info_t *out, int max_count)
{
    if (!out || max_count <= 0) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < 32 && count < max_count; i++) {
        char path[64];
        snprintf(path, sizeof(path), "\\\\.\\PhysicalDrive%d", i);
        scsi_dev_t *d = open_win_path(path);
        if (!d) {
            continue;
        }
        uint8_t raw[36];
        char vendor[9], product[17], rev[5];
        if (scsi_inquiry(d, raw, vendor, product, rev) == 0 &&
            scsi_is_jl_inquiry(vendor, product)) {
            memset(&out[count], 0, sizeof(out[count]));
            snprintf(out[count].path, sizeof(out[count].path), "%s", path);
            memcpy(out[count].vendor, vendor, sizeof(vendor));
            memcpy(out[count].product, product, sizeof(product));
            memcpy(out[count].rev, rev, sizeof(rev));
            count++;
        }
        scsi_close(d);
    }
    return count;
}

scsi_dev_t *scsi_open(const char *target)
{
    if (target && target[0] != '\0') {
        scsi_dev_t *d = open_win_path(target);
        if (!d) {
            fprintf(stderr, "[win32] Failed to open %s (err=%lu; try running as Administrator)\n",
                    target, (unsigned long)GetLastError());
        }
        return d;
    }

    scsi_dev_info_t found[8];
    int n = scsi_scan_jl(found, 8);
    if (n <= 0) {
        fprintf(stderr, "[win32] No JieLi PhysicalDrive found (run as Administrator).\n");
        return NULL;
    }
    return open_win_path(found[0].path);
}

int scsi_exec(scsi_dev_t *dev,
              const uint8_t *cdb, size_t cdb_len,
              void *buf, size_t len,
              scsi_dir_t dir,
              uint32_t timeout_ms,
              uint8_t *status_out)
{
    if (!dev || dev->handle == INVALID_HANDLE_VALUE || !cdb || cdb_len == 0 || cdb_len > 16) {
        return -1;
    }

    sptd_with_sense_t req;
    memset(&req, 0, sizeof(req));
    req.sptd.Length             = sizeof(SCSI_PASS_THROUGH_DIRECT);
    req.sptd.CdbLength          = (UCHAR)cdb_len;
    req.sptd.SenseInfoLength    = sizeof(req.sense);
    req.sptd.DataTransferLength = (ULONG)len;
    req.sptd.TimeOutValue       = (timeout_ms + 999U) / 1000U;
    if (req.sptd.TimeOutValue == 0U) {
        req.sptd.TimeOutValue = 5U;
    }
    req.sptd.DataBuffer         = buf;
    req.sptd.SenseInfoOffset    = offsetof(sptd_with_sense_t, sense);
    memcpy(req.sptd.Cdb, cdb, cdb_len);

    if (dir == SCSI_DIR_IN) {
        req.sptd.DataIn = SCSI_IOCTL_DATA_IN;
    } else if (dir == SCSI_DIR_OUT) {
        req.sptd.DataIn = SCSI_IOCTL_DATA_OUT;
    } else {
        req.sptd.DataIn = SCSI_IOCTL_DATA_UNSPECIFIED;
    }

    DWORD returned = 0;
    BOOL ok = DeviceIoControl(
        dev->handle,
        IOCTL_SCSI_PASS_THROUGH_DIRECT,
        &req, sizeof(req),
        &req, sizeof(req),
        &returned,
        NULL);
    if (!ok) {
        fprintf(stderr, "[win32] IOCTL_SCSI_PASS_THROUGH_DIRECT failed (err=%lu)\n",
                (unsigned long)GetLastError());
        return -1;
    }
    if (status_out) {
        *status_out = req.sptd.ScsiStatus;
    }
    return 0;
}

void scsi_close(scsi_dev_t *dev)
{
    if (!dev) {
        return;
    }
    if (dev->handle != INVALID_HANDLE_VALUE) {
        CloseHandle(dev->handle);
    }
    free(dev);
}

#endif /* _WIN32 */
