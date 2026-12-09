#ifndef AC79_CORE_BLE_H
#define AC79_CORE_BLE_H

#include "WString.h"
#include "bt_glue.h"

#include <stddef.h>
#include <stdint.h>

struct BleScanDevice {
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t  rssi;
    char    name[32];
};

/**
 * Open-source BLE Host (standard Bluetooth HCI over WL82 VHCI).
 *
 * Provides out-of-the-box BLE Controller startup, BD_ADDR query, BLE Advertising
 * (discoverable by phones/nRF Connect), passive BLE scanning, and raw HCI
 * passthrough for plugging in Apache NimBLE or BlueKitchen BTstack.
 */
class BLEClass {
public:
    static constexpr size_t kMaxScanDevices = 16U;

    bool begin(const char *device_name = "AC79-Xiaodu");
    void end(void);
    bool isActive(void) const { return active_; }

    bool startAdvertising(const char *device_name = nullptr);
    bool stopAdvertising(void);
    bool isAdvertising(void) const { return advertising_; }

    int scan(uint32_t duration_ms = 3000U);
    int scanCount(void) const { return (int)scan_count_; }
    const BleScanDevice *scanDevice(size_t idx) const;

    void macAddress(uint8_t out_mac[6]) const;
    String macAddress(void) const;

    /** Raw HCI interface for external open-source hosts (e.g. NimBLE / BTstack). */
    void setRawHciCallback(bt_hci_rx_cb_t cb) { raw_cb_ = cb; }
    int  sendRawHci(int packet_type, const uint8_t *packet, int size);

    /** Send a standard HCI command and wait for Command Complete (returns HCI status or -1). */
    int sendHciCommandSync(uint16_t opcode, const uint8_t *params, uint8_t param_len,
                           uint8_t *resp_out = nullptr, size_t resp_cap = 0U,
                           size_t *resp_len = nullptr, uint32_t timeout_ms = 500U);

private:
    static void onHciRxStatic(int packet_type, const uint8_t *packet, int size);
    void onHciRx(int packet_type, const uint8_t *packet, int size);
    void handleAdvReport(const uint8_t *data, size_t len);

    bool active_ = false;
    bool advertising_ = false;
    bool scanning_ = false;
    uint8_t bd_addr_[6] = {0};
    char device_name_[32] = "AC79-Xiaodu";

    volatile uint16_t wait_opcode_ = 0U;
    volatile bool     cmd_done_ = false;
    uint8_t           cmd_resp_[64] = {0};
    volatile size_t   cmd_resp_len_ = 0U;

    BleScanDevice scan_list_[kMaxScanDevices];
    size_t        scan_count_ = 0U;
    bt_hci_rx_cb_t raw_cb_ = nullptr;
};

extern BLEClass BLE;

#endif /* AC79_CORE_BLE_H */
