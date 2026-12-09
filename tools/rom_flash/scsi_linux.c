#ifdef __linux__

#include "scsi_transport.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <scsi/sg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

struct scsi_dev {
    int fd;
};

static scsi_dev_t *open_sg_path(const char *path)
{
    int fd = open(path, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        return NULL;
    }
    struct scsi_dev *d = (struct scsi_dev *)calloc(1, sizeof(*d));
    if (!d) {
        close(fd);
        return NULL;
    }
    d->fd = fd;
    return d;
}

int scsi_scan_jl(scsi_dev_info_t *out, int max_count)
{
    if (!out || max_count <= 0) {
        return 0;
    }
    DIR *dir = opendir("/dev");
    if (!dir) {
        return -1;
    }

    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && count < max_count) {
        if (strncmp(ent->d_name, "sg", 2) != 0) {
            continue;
        }
        char path[128];
        snprintf(path, sizeof(path), "/dev/%s", ent->d_name);
        scsi_dev_t *d = open_sg_path(path);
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
    closedir(dir);
    return count;
}

scsi_dev_t *scsi_open(const char *target)
{
    if (target && target[0] != '\0') {
        scsi_dev_t *d = open_sg_path(target);
        if (!d) {
            fprintf(stderr, "[linux] Failed to open %s: %s\n", target, strerror(errno));
        }
        return d;
    }

    scsi_dev_info_t found[8];
    int n = scsi_scan_jl(found, 8);
    if (n <= 0) {
        fprintf(stderr, "[linux] No JieLi /dev/sg* device found (check udev permissions or sudo).\n");
        return NULL;
    }
    return open_sg_path(found[0].path);
}

int scsi_exec(scsi_dev_t *dev,
              const uint8_t *cdb, size_t cdb_len,
              void *buf, size_t len,
              scsi_dir_t dir,
              uint32_t timeout_ms,
              uint8_t *status_out)
{
    if (!dev || dev->fd < 0 || !cdb || cdb_len == 0 || cdb_len > 16) {
        return -1;
    }
    if (timeout_ms == 0U) {
        timeout_ms = 5000U;
    }

    uint8_t sense[32];
    memset(sense, 0, sizeof(sense));

    sg_io_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.interface_id = 'S';
    hdr.cmdp         = (unsigned char *)cdb;
    hdr.cmd_len      = (unsigned char)cdb_len;
    hdr.sbp          = sense;
    hdr.mx_sb_len    = sizeof(sense);
    hdr.dxferp       = buf;
    hdr.dxfer_len    = (unsigned int)len;
    hdr.timeout      = timeout_ms;

    if (dir == SCSI_DIR_IN) {
        hdr.dxfer_direction = SG_DXFER_FROM_DEV;
    } else if (dir == SCSI_DIR_OUT) {
        hdr.dxfer_direction = SG_DXFER_TO_DEV;
    } else {
        hdr.dxfer_direction = SG_DXFER_NONE;
    }

    if (ioctl(dev->fd, SG_IO, &hdr) < 0) {
        fprintf(stderr, "[linux] ioctl(SG_IO) failed: %s\n", strerror(errno));
        return -1;
    }
    if (status_out) {
        *status_out = hdr.status;
    }
    return 0;
}

void scsi_close(scsi_dev_t *dev)
{
    if (!dev) {
        return;
    }
    if (dev->fd >= 0) {
        close(dev->fd);
    }
    free(dev);
}

#endif /* __linux__ */
