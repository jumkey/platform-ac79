#include "scsi_transport.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void copy_trimmed_ascii(char *dst, const uint8_t *src, size_t n)
{
    size_t end = n;
    while (end > 0 && (src[end - 1] == ' ' || src[end - 1] == '\0')) {
        end--;
    }
    for (size_t i = 0; i < end; i++) {
        dst[i] = isprint(src[i]) ? (char)src[i] : '.';
    }
    dst[end] = '\0';
}

int scsi_inquiry(scsi_dev_t *dev, uint8_t raw36[36],
                 char vendor[9], char product[17], char rev[5])
{
    uint8_t cdb[6] = { 0x12, 0x00, 0x00, 0x00, 36, 0x00 };
    uint8_t buf[36];
    memset(buf, 0, sizeof(buf));
    uint8_t status = 0;

    if (scsi_exec(dev, cdb, sizeof(cdb), buf, sizeof(buf), SCSI_DIR_IN, 3000U, &status) != 0) {
        return -1;
    }
    if (status != 0U) {
        return -2;
    }
    if (raw36) {
        memcpy(raw36, buf, 36);
    }
    if (vendor) {
        copy_trimmed_ascii(vendor, &buf[8], 8);
    }
    if (product) {
        copy_trimmed_ascii(product, &buf[16], 16);
    }
    if (rev) {
        copy_trimmed_ascii(rev, &buf[32], 4);
    }
    return 0;
}

static int str_starts_ci(const char *s, const char *prefix)
{
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) {
            return 0;
        }
        s++;
        prefix++;
    }
    return 1;
}

int scsi_is_jl_inquiry(const char *vendor, const char *product)
{
    if (!vendor || !product) {
        return 0;
    }
    return str_starts_ci(product, "UBOOT") ||
           str_starts_ci(product, "UDISK") ||
           str_starts_ci(product, "DEVICE") ||
           str_starts_ci(vendor, "WL82") ||
           str_starts_ci(vendor, "WL80") ||
           str_starts_ci(vendor, "JL") ||
           str_starts_ci(vendor, "BR");
}

static void hexdump(const uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i += 16) {
        printf("%04zx: ", i);
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) {
                printf("%02x ", buf[i + j]);
            } else {
                printf("   ");
            }
        }
        printf(" |");
        for (size_t j = 0; j < 16 && i + j < len; j++) {
            uint8_t c = buf[i + j];
            putchar(isprint(c) ? (char)c : '.');
        }
        printf("|\n");
    }
}

static int parse_hex_bytes(const char *hex, uint8_t *out, size_t max_len)
{
    size_t count = 0;
    while (*hex) {
        while (*hex == ' ' || *hex == ':' || *hex == '-') {
            hex++;
        }
        if (*hex == '\0') {
            break;
        }
        if (!isxdigit((unsigned char)hex[0]) || !isxdigit((unsigned char)hex[1])) {
            return -1;
        }
        if (count >= max_len) {
            return -1;
        }
        char pair[3] = { hex[0], hex[1], '\0' };
        out[count++] = (uint8_t)strtoul(pair, NULL, 16);
        hex += 2;
    }
    return (int)count;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage:\n"
            "  %s scan\n"
            "  %s inquiry [--dev <device>]\n"
            "  %s cdb <hex_cdb> [--in <len> | --out <file>] [--dev <device>]\n",
            prog, prog, prog);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }

    const char *cmd = argv[1];
    const char *dev_path = NULL;

    if (strcmp(cmd, "scan") == 0) {
        scsi_dev_info_t devs[16];
        int n = scsi_scan_jl(devs, 16);
        if (n < 0) {
            fprintf(stderr, "scan failed\n");
            return 1;
        }
        if (n == 0) {
            printf("No JieLi Mask ROM / UBOOT devices found.\n");
            return 0;
        }
        for (int i = 0; i < n; i++) {
            printf("[%d] path=%s vid=%04x pid=%04x vendor=\"%s\" product=\"%s\" rev=\"%s\"\n",
                   i, devs[i].path, devs[i].vid, devs[i].pid,
                   devs[i].vendor, devs[i].product, devs[i].rev);
        }
        return 0;
    }

    if (strcmp(cmd, "inquiry") == 0) {
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) {
                dev_path = argv[++i];
            }
        }
        scsi_dev_t *dev = scsi_open(dev_path);
        if (!dev) {
            return 1;
        }
        uint8_t raw[36];
        char vendor[9], product[17], rev[5];
        int rc = scsi_inquiry(dev, raw, vendor, product, rev);
        scsi_close(dev);
        if (rc != 0) {
            fprintf(stderr, "INQUIRY failed (rc=%d)\n", rc);
            return 1;
        }
        printf("Vendor : \"%s\"\n", vendor);
        printf("Product: \"%s\"\n", product);
        printf("Rev    : \"%s\"\n", rev);
        hexdump(raw, sizeof(raw));
        return 0;
    }

    if (strcmp(cmd, "cdb") == 0) {
        if (argc < 3) {
            print_usage(argv[0]);
            return 1;
        }
        uint8_t cdb[16];
        int cdb_len = parse_hex_bytes(argv[2], cdb, sizeof(cdb));
        if (cdb_len < 6 || cdb_len > 16) {
            fprintf(stderr, "Invalid CDB hex (must be 6..16 bytes)\n");
            return 1;
        }
        scsi_dir_t dir = SCSI_DIR_NONE;
        size_t xfer_len = 0;
        const char *out_file = NULL;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) {
                dev_path = argv[++i];
            } else if (strcmp(argv[i], "--in") == 0 && i + 1 < argc) {
                dir = SCSI_DIR_IN;
                xfer_len = (size_t)strtoul(argv[++i], NULL, 0);
            } else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
                dir = SCSI_DIR_OUT;
                out_file = argv[++i];
            }
        }

        uint8_t *buf = NULL;
        if (dir == SCSI_DIR_OUT && out_file) {
            FILE *fp = fopen(out_file, "rb");
            if (!fp) {
                perror("fopen");
                return 1;
            }
            fseek(fp, 0, SEEK_END);
            long fsz = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            if (fsz < 0) {
                fclose(fp);
                return 1;
            }
            xfer_len = (size_t)fsz;
            buf = (uint8_t *)malloc(xfer_len > 0 ? xfer_len : 1);
            if (!buf || (xfer_len > 0 && fread(buf, 1, xfer_len, fp) != xfer_len)) {
                fclose(fp);
                free(buf);
                return 1;
            }
            fclose(fp);
        } else if (dir == SCSI_DIR_IN && xfer_len > 0) {
            buf = (uint8_t *)calloc(1, xfer_len);
            if (!buf) {
                return 1;
            }
        }

        scsi_dev_t *dev = scsi_open(dev_path);
        if (!dev) {
            free(buf);
            return 1;
        }
        uint8_t status = 0;
        int rc = scsi_exec(dev, cdb, (size_t)cdb_len, buf, xfer_len, dir, 5000U, &status);
        scsi_close(dev);
        if (rc != 0) {
            fprintf(stderr, "SCSI command failed\n");
            free(buf);
            return 1;
        }
        printf("SCSI status: 0x%02x\n", (unsigned)status);
        if (dir == SCSI_DIR_IN && buf && xfer_len > 0) {
            hexdump(buf, xfer_len);
        }
        free(buf);
        return (status == 0U) ? 0 : 2;
    }

    print_usage(argv[0]);
    return 1;
}
