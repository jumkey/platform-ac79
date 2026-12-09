#ifdef __APPLE__

#include "scsi_transport.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BOT_CBW_SIGNATURE 0x43425355U /* "USBC" */
#define BOT_CSW_SIGNATURE 0x53425355U /* "USBS" */

struct scsi_dev {
    IOUSBDeviceInterface300    **dev_if;
    IOUSBInterfaceInterface300 **intf_if;
    uint8_t                      pipe_in;
    uint8_t                      pipe_out;
    uint32_t                     tag;
    uint16_t                     vid;
    uint16_t                     pid;
    uint32_t                     loc_id;
};

static int cf_get_u32_prop(io_service_t svc, CFStringRef key, uint32_t *out)
{
    CFTypeRef ref = IORegistryEntryCreateCFProperty(svc, key, kCFAllocatorDefault, 0);
    if (!ref) {
        return 0;
    }
    int ok = 0;
    if (CFGetTypeID(ref) == CFNumberGetTypeID()) {
        SInt64 val = 0;
        if (CFNumberGetValue((CFNumberRef)ref, kCFNumberSInt64Type, &val)) {
            *out = (uint32_t)val;
            ok = 1;
        }
    }
    CFRelease(ref);
    return ok;
}

static IOUSBDeviceInterface300 **query_usb_device_if(io_service_t svc)
{
    IOCFPlugInInterface **plug = NULL;
    SInt32 score = 0;
    kern_return_t kr = IOCreatePlugInInterfaceForService(
        svc, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID, &plug, &score);
    if (kr != KERN_SUCCESS || !plug) {
        return NULL;
    }
    IOUSBDeviceInterface300 **dev_if = NULL;
    HRESULT hr = (*plug)->QueryInterface(
        plug, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID300), (LPVOID *)&dev_if);
    (*plug)->Release(plug);
    if (hr != S_OK || !dev_if) {
        return NULL;
    }
    return dev_if;
}

static IOUSBInterfaceInterface300 **query_usb_intf_if(io_service_t svc)
{
    IOCFPlugInInterface **plug = NULL;
    SInt32 score = 0;
    kern_return_t kr = IOCreatePlugInInterfaceForService(
        svc, kIOUSBInterfaceUserClientTypeID, kIOCFPlugInInterfaceID, &plug, &score);
    if (kr != KERN_SUCCESS || !plug) {
        return NULL;
    }
    IOUSBInterfaceInterface300 **intf_if = NULL;
    HRESULT hr = (*plug)->QueryInterface(
        plug, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID300), (LPVOID *)&intf_if);
    (*plug)->Release(plug);
    if (hr != S_OK || !intf_if) {
        return NULL;
    }
    return intf_if;
}

static io_service_t find_jl_usb_service(uint32_t want_loc, uint16_t want_pid)
{
    CFMutableDictionaryRef match = IOServiceMatching(kIOUSBDeviceClassName);
    if (!match) {
        return IO_OBJECT_NULL;
    }
    io_iterator_t iter = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, match, &iter);
    if (kr != KERN_SUCCESS) {
        return IO_OBJECT_NULL;
    }

    io_service_t found = IO_OBJECT_NULL;
    io_service_t svc;
    while ((svc = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        uint32_t vid = 0, pid = 0, loc = 0;
        if (cf_get_u32_prop(svc, CFSTR("idVendor"), &vid) && vid == JL_USB_VID) {
            (void)cf_get_u32_prop(svc, CFSTR("idProduct"), &pid);
            (void)cf_get_u32_prop(svc, CFSTR("locationID"), &loc);
            if ((want_loc == 0U || loc == want_loc) &&
                (want_pid == 0U || (uint16_t)pid == want_pid)) {
                found = svc;
                break;
            }
        }
        IOObjectRelease(svc);
    }
    IOObjectRelease(iter);
    return found;
}

int scsi_scan_jl(scsi_dev_info_t *out, int max_count)
{
    if (!out || max_count <= 0) {
        return 0;
    }
    CFMutableDictionaryRef match = IOServiceMatching(kIOUSBDeviceClassName);
    if (!match) {
        return -1;
    }
    io_iterator_t iter = IO_OBJECT_NULL;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, match, &iter);
    if (kr != KERN_SUCCESS) {
        return -1;
    }

    int count = 0;
    io_service_t svc;
    while ((svc = IOIteratorNext(iter)) != IO_OBJECT_NULL && count < max_count) {
        uint32_t vid = 0, pid = 0, loc = 0;
        if (cf_get_u32_prop(svc, CFSTR("idVendor"), &vid) && vid == JL_USB_VID) {
            (void)cf_get_u32_prop(svc, CFSTR("idProduct"), &pid);
            (void)cf_get_u32_prop(svc, CFSTR("locationID"), &loc);
            memset(&out[count], 0, sizeof(out[count]));
            snprintf(out[count].path, sizeof(out[count].path), "usb:0x%08x", loc);
            out[count].vid = (uint16_t)vid;
            out[count].pid = (uint16_t)pid;
            snprintf(out[count].vendor, sizeof(out[count].vendor), "JL_USB");
            snprintf(out[count].product, sizeof(out[count].product), "PID_%04X", (unsigned)pid);
            count++;
        }
        IOObjectRelease(svc);
    }
    IOObjectRelease(iter);
    return count;
}

static int claim_msc_interface(struct scsi_dev *d)
{
    IOUSBFindInterfaceRequest req;
    req.bInterfaceClass    = 0x08; /* Mass Storage */
    req.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
    req.bInterfaceProtocol = 0x50; /* Bulk-Only Transport */
    req.bAlternateSetting  = kIOUSBFindInterfaceDontCare;

    io_iterator_t iter = IO_OBJECT_NULL;
    IOReturn kr = (*d->dev_if)->CreateInterfaceIterator(d->dev_if, &req, &iter);
    if (kr != kIOReturnSuccess) {
        return -1;
    }

    int ok = -1;
    io_service_t intf_svc;
    while ((intf_svc = IOIteratorNext(iter)) != IO_OBJECT_NULL) {
        IOUSBInterfaceInterface300 **intf = query_usb_intf_if(intf_svc);
        IOObjectRelease(intf_svc);
        if (!intf) {
            continue;
        }
        kr = (*intf)->USBInterfaceOpenSeize(intf);
        if (kr != kIOReturnSuccess) {
            kr = (*intf)->USBInterfaceOpen(intf);
        }
        if (kr != kIOReturnSuccess) {
            (*intf)->Release(intf);
            continue;
        }

        UInt8 num_ep = 0;
        (*intf)->GetNumEndpoints(intf, &num_ep);
        uint8_t p_in = 0, p_out = 0;
        for (UInt8 i = 1; i <= num_ep; i++) {
            UInt8 dir = 0, num = 0, xfer = 0, interval = 0;
            UInt16 max_pkt = 0;
            if ((*intf)->GetPipeProperties(intf, i, &dir, &num, &xfer, &max_pkt, &interval) == kIOReturnSuccess) {
                if (xfer == kUSBBulk) {
                    if (dir == kUSBIn && p_in == 0) {
                        p_in = i;
                    } else if (dir == kUSBOut && p_out == 0) {
                        p_out = i;
                    }
                }
            }
        }
        if (p_in != 0 && p_out != 0) {
            d->intf_if  = intf;
            d->pipe_in  = p_in;
            d->pipe_out = p_out;
            ok = 0;
            break;
        }
        (*intf)->USBInterfaceClose(intf);
        (*intf)->Release(intf);
    }

    IOObjectRelease(iter);
    return ok;
}

scsi_dev_t *scsi_open(const char *target)
{
    uint32_t want_loc = 0U;
    if (target && strncmp(target, "usb:", 4) == 0) {
        want_loc = (uint32_t)strtoul(target + 4, NULL, 0);
    }

    io_service_t svc = find_jl_usb_service(want_loc, 0U);
    if (svc == IO_OBJECT_NULL) {
        fprintf(stderr, "[macos] No JieLi USB device (VID 0x4C4A) found.\n");
        return NULL;
    }

    uint32_t vid = 0, pid = 0, loc = 0;
    (void)cf_get_u32_prop(svc, CFSTR("idVendor"), &vid);
    (void)cf_get_u32_prop(svc, CFSTR("idProduct"), &pid);
    (void)cf_get_u32_prop(svc, CFSTR("locationID"), &loc);

    IOUSBDeviceInterface300 **dev_if = query_usb_device_if(svc);
    IOObjectRelease(svc);
    if (!dev_if) {
        fprintf(stderr, "[macos] Failed to query IOUSBDeviceInterface300.\n");
        return NULL;
    }

    struct scsi_dev *d = (struct scsi_dev *)calloc(1, sizeof(*d));
    if (!d) {
        (*dev_if)->Release(dev_if);
        return NULL;
    }
    d->dev_if = dev_if;
    d->vid    = (uint16_t)vid;
    d->pid    = (uint16_t)pid;
    d->loc_id = loc;
    d->tag    = 1U;

    IOReturn kr = (*d->dev_if)->USBDeviceOpenSeize(d->dev_if);
    if (kr != kIOReturnSuccess) {
        kr = (*d->dev_if)->USBDeviceOpen(d->dev_if);
    }

    /* Try claiming MSC interface; if AppleUSBMassStorageDriver owns it, capture via re-enumerate. */
    if (kr == kIOReturnSuccess && claim_msc_interface(d) == 0) {
        return d;
    }

    /* Detach kernel mass-storage driver via kUSBReEnumerateCaptureDeviceMask (requires root/sudo). */
    if (kr != kIOReturnSuccess) {
        /* Need device handle open or capture directly */
    }
    IOReturn cap_kr = (*d->dev_if)->USBDeviceReEnumerate(d->dev_if, kUSBReEnumerateCaptureDeviceMask);
    if (kr == kIOReturnSuccess) {
        (*d->dev_if)->USBDeviceClose(d->dev_if);
    }
    (*d->dev_if)->Release(d->dev_if);
    d->dev_if = NULL;

    if (cap_kr != kIOReturnSuccess) {
        if (cap_kr == kIOReturnNotPrivileged) {
            fprintf(stderr, "[macos] Kernel mass-storage driver owns device 4C4A:%04X; re-run with sudo to detach it.\n",
                    (unsigned)pid);
        } else {
            fprintf(stderr, "[macos] USBDeviceReEnumerate(capture) failed: 0x%08x\n", (unsigned)cap_kr);
        }
        free(d);
        return NULL;
    }

    /* Wait for captured device to re-appear at the same locationID. */
    for (int attempt = 0; attempt < 30; attempt++) {
        usleep(100000);
        io_service_t nsvc = find_jl_usb_service(loc, (uint16_t)pid);
        if (nsvc == IO_OBJECT_NULL) {
            continue;
        }
        IOUSBDeviceInterface300 **ndev = query_usb_device_if(nsvc);
        IOObjectRelease(nsvc);
        if (!ndev) {
            continue;
        }
        IOReturn okr = (*ndev)->USBDeviceOpenSeize(ndev);
        if (okr != kIOReturnSuccess) {
            okr = (*ndev)->USBDeviceOpen(ndev);
        }
        if (okr == kIOReturnSuccess) {
            d->dev_if = ndev;
            IOUSBConfigurationDescriptorPtr cfg = NULL;
            if ((*d->dev_if)->GetConfigurationDescriptorPtr(d->dev_if, 0, &cfg) == kIOReturnSuccess && cfg) {
                (void)(*d->dev_if)->SetConfiguration(d->dev_if, cfg->bConfigurationValue);
            }
            if (claim_msc_interface(d) == 0) {
                return d;
            }
            (*d->dev_if)->USBDeviceClose(d->dev_if);
        }
        (*ndev)->Release(ndev);
        d->dev_if = NULL;
    }

    fprintf(stderr, "[macos] Timed out waiting for captured USB device 4C4A:%04X.\n", (unsigned)pid);
    free(d);
    return NULL;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int scsi_exec(scsi_dev_t *dev,
              const uint8_t *cdb, size_t cdb_len,
              void *buf, size_t len,
              scsi_dir_t dir,
              uint32_t timeout_ms,
              uint8_t *status_out)
{
    if (!dev || !dev->intf_if || !cdb || cdb_len == 0 || cdb_len > 16) {
        return -1;
    }
    if (timeout_ms == 0U) {
        timeout_ms = 5000U;
    }

    uint32_t tag = dev->tag++;
    uint8_t cbw[31];
    memset(cbw, 0, sizeof(cbw));
    put_le32(&cbw[0], BOT_CBW_SIGNATURE);
    put_le32(&cbw[4], tag);
    put_le32(&cbw[8], (uint32_t)len);
    cbw[12] = (dir == SCSI_DIR_IN) ? 0x80U : 0x00U;
    cbw[13] = 0x00U; /* LUN 0 */
    cbw[14] = (uint8_t)cdb_len;
    memcpy(&cbw[15], cdb, cdb_len);

    IOReturn kr = (*dev->intf_if)->WritePipeTO(dev->intf_if, dev->pipe_out, cbw, sizeof(cbw), timeout_ms, timeout_ms);
    if (kr != kIOReturnSuccess) {
        fprintf(stderr, "[macos] BOT CBW WritePipeTO failed: 0x%08x\n", (unsigned)kr);
        return -1;
    }

    if (len > 0U && buf != NULL) {
        if (dir == SCSI_DIR_OUT) {
            kr = (*dev->intf_if)->WritePipeTO(dev->intf_if, dev->pipe_out, buf, (UInt32)len, timeout_ms, timeout_ms);
            if (kr == kIOUSBPipeStalled) {
                (*dev->intf_if)->ClearPipeStallBothEnds(dev->intf_if, dev->pipe_out);
            } else if (kr != kIOReturnSuccess) {
                fprintf(stderr, "[macos] BOT DATA-OUT failed: 0x%08x\n", (unsigned)kr);
                return -1;
            }
        } else if (dir == SCSI_DIR_IN) {
            UInt32 got = (UInt32)len;
            kr = (*dev->intf_if)->ReadPipeTO(dev->intf_if, dev->pipe_in, buf, &got, timeout_ms, timeout_ms);
            if (kr == kIOUSBPipeStalled) {
                (*dev->intf_if)->ClearPipeStallBothEnds(dev->intf_if, dev->pipe_in);
            } else if (kr != kIOReturnSuccess) {
                fprintf(stderr, "[macos] BOT DATA-IN failed: 0x%08x\n", (unsigned)kr);
                return -1;
            }
        }
    }

    uint8_t csw[13];
    UInt32 csw_len = sizeof(csw);
    kr = (*dev->intf_if)->ReadPipeTO(dev->intf_if, dev->pipe_in, csw, &csw_len, timeout_ms, timeout_ms);
    if (kr == kIOUSBPipeStalled) {
        (*dev->intf_if)->ClearPipeStallBothEnds(dev->intf_if, dev->pipe_in);
        csw_len = sizeof(csw);
        kr = (*dev->intf_if)->ReadPipeTO(dev->intf_if, dev->pipe_in, csw, &csw_len, timeout_ms, timeout_ms);
    }
    if (kr != kIOReturnSuccess || csw_len != sizeof(csw)) {
        fprintf(stderr, "[macos] BOT CSW ReadPipeTO failed: 0x%08x (len=%u)\n", (unsigned)kr, (unsigned)csw_len);
        return -1;
    }

    if (get_le32(&csw[0]) != BOT_CSW_SIGNATURE || get_le32(&csw[4]) != tag) {
        fprintf(stderr, "[macos] BOT CSW mismatch: sig=0x%08x tag=0x%08x (expect 0x%08x)\n",
                (unsigned)get_le32(&csw[0]), (unsigned)get_le32(&csw[4]), (unsigned)tag);
        return -1;
    }

    if (status_out) {
        *status_out = csw[12];
    }
    return 0;
}

void scsi_close(scsi_dev_t *dev)
{
    if (!dev) {
        return;
    }
    if (dev->intf_if) {
        (*dev->intf_if)->USBInterfaceClose(dev->intf_if);
        (*dev->intf_if)->Release(dev->intf_if);
    }
    if (dev->dev_if) {
        (*dev->dev_if)->USBDeviceClose(dev->dev_if);
        (*dev->dev_if)->Release(dev->dev_if);
    }
    free(dev);
}

#endif /* __APPLE__ */
