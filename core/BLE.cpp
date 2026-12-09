#include "BLE.h"
#include "Arduino.h"

#include <cstdio>
#include <cstring>

BLEClass BLE;

namespace {

static const uint16_t kHciReset               = 0x0C03U;
static const uint16_t kHciReadBdAddr          = 0x1009U;
static const uint16_t kHciLeSetEventMask      = 0x2001U;
static const uint16_t kHciLeSetAdvParams      = 0x2006U;
static const uint16_t kHciLeSetAdvData        = 0x2008U;
static const uint16_t kHciLeSetAdvEnable      = 0x200AU;
static const uint16_t kHciLeSetScanParams     = 0x200BU;
static const uint16_t kHciLeSetScanEnable     = 0x200CU;

static const uint8_t  kEvtCommandComplete     = 0x0EU;
static const uint8_t  kEvtLeMeta              = 0x3EU;
static const uint8_t  kLeSubEvtAdvReport      = 0x02U;

} /* namespace */

void BLEClass::onHciRxStatic(int packet_type, const uint8_t *packet, int size)
{
    BLE.onHciRx(packet_type, packet, size);
}

void BLEClass::onHciRx(int packet_type, const uint8_t *packet, int size)
{
    if (raw_cb_ != nullptr) {
        raw_cb_(packet_type, packet, size);
    }

    if (packet_type != BT_HCI_TYPE_EVT || packet == nullptr || size < 2) {
        return;
    }

    uint8_t evt_code = packet[0];
    uint8_t plen = packet[1];
    if ((size_t)size < (size_t)plen + 2U) {
        return;
    }

    if (evt_code == kEvtCommandComplete && plen >= 4U) {
        uint16_t opcode = (uint16_t)packet[3] | ((uint16_t)packet[4] << 8);
        if (opcode == wait_opcode_ && !cmd_done_) {
            size_t ret_len = (size_t)plen - 3U; /* starts at status byte */
            if (ret_len > sizeof(cmd_resp_)) {
                ret_len = sizeof(cmd_resp_);
            }
            std::memcpy(cmd_resp_, packet + 5, ret_len);
            cmd_resp_len_ = ret_len;
            cmd_done_ = true;
        }
        return;
    }

    if (evt_code == kEvtLeMeta && plen >= 2U && scanning_) {
        if (packet[2] == kLeSubEvtAdvReport) {
            handleAdvReport(packet + 3, (size_t)plen - 1U);
        }
    }
}

void BLEClass::handleAdvReport(const uint8_t *data, size_t len)
{
    if (len < 12U) {
        return;
    }
    uint8_t num_reports = data[0];
    size_t pos = 1U;

    for (uint8_t r = 0U; r < num_reports && pos + 10U <= len; r++) {
        uint8_t addr_type = data[pos + 1U];
        const uint8_t *addr = data + pos + 2U;
        uint8_t data_len = data[pos + 8U];
        if (pos + 10U + data_len > len) {
            break;
        }
        const uint8_t *ad = data + pos + 9U;
        int8_t rssi = (int8_t)data[pos + 9U + data_len];
        pos += 10U + data_len;

        /* Parse AD structures for Complete (0x09) or Shortened (0x08) Local Name. */
        char parsed_name[32] = {0};
        size_t ap = 0U;
        while (ap + 1U < data_len) {
            uint8_t flen = ad[ap];
            if (flen == 0U || ap + 1U + flen > data_len) {
                break;
            }
            uint8_t ftype = ad[ap + 1U];
            if ((ftype == 0x09U || ftype == 0x08U) && flen > 1U) {
                size_t nlen = (size_t)(flen - 1U);
                if (nlen >= sizeof(parsed_name)) {
                    nlen = sizeof(parsed_name) - 1U;
                }
                std::memcpy(parsed_name, ad + ap + 2U, nlen);
                parsed_name[nlen] = '\0';
            }
            ap += (size_t)flen + 1U;
        }

        /* Update existing device or append new one. */
        size_t slot = scan_count_;
        for (size_t i = 0U; i < scan_count_; i++) {
            if (std::memcmp(scan_list_[i].addr, addr, 6U) == 0) {
                slot = i;
                break;
            }
        }
        if (slot < kMaxScanDevices) {
            if (slot == scan_count_) {
                std::memset(&scan_list_[slot], 0, sizeof(scan_list_[slot]));
                std::memcpy(scan_list_[slot].addr, addr, 6U);
                scan_list_[slot].addr_type = addr_type;
                scan_count_++;
            }
            scan_list_[slot].rssi = rssi;
            if (parsed_name[0] != '\0') {
                std::strncpy(scan_list_[slot].name, parsed_name, sizeof(scan_list_[slot].name) - 1U);
            }
        }
    }
}

int BLEClass::sendRawHci(int packet_type, const uint8_t *packet, int size)
{
    return bt_hci_send_packet(packet_type, packet, size);
}

int BLEClass::sendHciCommandSync(uint16_t opcode, const uint8_t *params, uint8_t param_len,
                                 uint8_t *resp_out, size_t resp_cap,
                                 size_t *resp_len, uint32_t timeout_ms)
{
    if (!bt_controller_is_ready()) {
        return -1;
    }

    uint8_t cmd[259];
    cmd[0] = (uint8_t)(opcode & 0xFFU);
    cmd[1] = (uint8_t)((opcode >> 8) & 0xFFU);
    cmd[2] = param_len;
    if (param_len > 0U && params != nullptr) {
        std::memcpy(cmd + 3, params, param_len);
    }

    wait_opcode_ = opcode;
    cmd_resp_len_ = 0U;
    cmd_done_ = false;

    if (bt_hci_send_packet(BT_HCI_TYPE_CMD, cmd, (int)param_len + 3) != 0) {
        wait_opcode_ = 0U;
        return -1;
    }

    uint32_t t0 = millis();
    while (!cmd_done_ && (uint32_t)(millis() - t0) < timeout_ms) {
        delay(2);
    }
    wait_opcode_ = 0U;

    if (!cmd_done_ || cmd_resp_len_ == 0U) {
        return -1;
    }
    if (resp_out != nullptr && resp_cap > 0U) {
        size_t copy = (cmd_resp_len_ < resp_cap) ? cmd_resp_len_ : resp_cap;
        std::memcpy(resp_out, cmd_resp_, copy);
    }
    if (resp_len != nullptr) {
        *resp_len = cmd_resp_len_;
    }
    return (int)cmd_resp_[0]; /* HCI status byte (0 = success) */
}

bool BLEClass::begin(const char *device_name)
{
    if (device_name != nullptr && device_name[0] != '\0') {
        std::strncpy(device_name_, device_name, sizeof(device_name_) - 1U);
        device_name_[sizeof(device_name_) - 1U] = '\0';
    }

    bt_hci_set_rx_callback(onHciRxStatic);
    if (bt_controller_init() != 0) {
        return false;
    }

    if (sendHciCommandSync(kHciReset, nullptr, 0U) != 0) {
        return false;
    }

    /* Read controller BD_ADDR. */
    uint8_t resp[16] = {0};
    size_t rlen = 0U;
    if (sendHciCommandSync(kHciReadBdAddr, nullptr, 0U, resp, sizeof(resp), &rlen) == 0 &&
        rlen >= 7U) {
        /* HCI returns BD_ADDR LSB-first; store MSB-first for display. */
        for (int i = 0; i < 6; i++) {
            bd_addr_[i] = resp[6 - i];
        }
    }

    /* Enable all standard LE Meta events (Adv Report, Conn Complete, etc.). */
    const uint8_t le_mask[8] = { 0x1FU, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U };
    (void)sendHciCommandSync(kHciLeSetEventMask, le_mask, sizeof(le_mask));

    active_ = true;
    return true;
}

void BLEClass::end(void)
{
    if (advertising_) {
        (void)stopAdvertising();
    }
    scanning_ = false;
    active_ = false;
    bt_controller_deinit();
    bt_hci_set_rx_callback(nullptr);
}

bool BLEClass::startAdvertising(const char *device_name)
{
    if (!active_) {
        return false;
    }
    if (device_name != nullptr && device_name[0] != '\0') {
        std::strncpy(device_name_, device_name, sizeof(device_name_) - 1U);
        device_name_[sizeof(device_name_) - 1U] = '\0';
    }

    /* 100 ms interval (0x00A0 * 0.625 ms), ADV_IND connectable undirected, all 3 channels. */
    const uint8_t adv_params[15] = {
        0xA0U, 0x00U, /* min interval */
        0xA0U, 0x00U, /* max interval */
        0x00U,        /* ADV_IND */
        0x00U,        /* own_addr_type: public */
        0x00U,        /* peer_addr_type */
        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, /* peer_addr */
        0x07U,        /* channels 37, 38, 39 */
        0x00U         /* filter policy */
    };
    if (sendHciCommandSync(kHciLeSetAdvParams, adv_params, sizeof(adv_params)) != 0) {
        return false;
    }

    /* Build AD payload: Flags (0x06) + Complete Local Name (0x09). */
    uint8_t adv_data[32] = {0};
    size_t nlen = std::strlen(device_name_);
    if (nlen > 26U) {
        nlen = 26U;
    }
    adv_data[0] = (uint8_t)(3U + 2U + nlen); /* total AD length */
    adv_data[1] = 2U;    /* Flags field len */
    adv_data[2] = 0x01U; /* AD Type: Flags */
    adv_data[3] = 0x06U; /* LE General Discoverable | BR/EDR Not Supported */
    adv_data[4] = (uint8_t)(nlen + 1U);
    adv_data[5] = 0x09U; /* AD Type: Complete Local Name */
    std::memcpy(adv_data + 6, device_name_, nlen);

    if (sendHciCommandSync(kHciLeSetAdvData, adv_data, sizeof(adv_data)) != 0) {
        return false;
    }

    const uint8_t en = 1U;
    if (sendHciCommandSync(kHciLeSetAdvEnable, &en, 1U) != 0) {
        return false;
    }
    advertising_ = true;
    return true;
}

bool BLEClass::stopAdvertising(void)
{
    if (!active_) {
        return false;
    }
    const uint8_t dis = 0U;
    bool ok = (sendHciCommandSync(kHciLeSetAdvEnable, &dis, 1U) == 0);
    advertising_ = false;
    return ok;
}

int BLEClass::scan(uint32_t duration_ms)
{
    if (!active_) {
        return -1;
    }
    scan_count_ = 0U;

    /* Passive scan, 60 ms interval (0x0060), 30 ms window (0x0030). */
    const uint8_t scan_params[7] = {
        0x00U,        /* passive scan */
        0x60U, 0x00U, /* interval */
        0x30U, 0x00U, /* window */
        0x00U,        /* own_addr_type: public */
        0x00U         /* accept all */
    };
    if (sendHciCommandSync(kHciLeSetScanParams, scan_params, sizeof(scan_params)) != 0) {
        return -1;
    }

    scanning_ = true;
    const uint8_t en[2] = { 1U, 1U }; /* enable=1, filter_duplicates=1 */
    if (sendHciCommandSync(kHciLeSetScanEnable, en, sizeof(en)) != 0) {
        scanning_ = false;
        return -1;
    }

    delay(duration_ms);

    const uint8_t dis[2] = { 0U, 0U };
    (void)sendHciCommandSync(kHciLeSetScanEnable, dis, sizeof(dis));
    scanning_ = false;
    return (int)scan_count_;
}

const BleScanDevice *BLEClass::scanDevice(size_t idx) const
{
    if (idx >= scan_count_) {
        return nullptr;
    }
    return &scan_list_[idx];
}

void BLEClass::macAddress(uint8_t out_mac[6]) const
{
    if (out_mac != nullptr) {
        std::memcpy(out_mac, bd_addr_, 6U);
    }
}

String BLEClass::macAddress(void) const
{
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  bd_addr_[0], bd_addr_[1], bd_addr_[2],
                  bd_addr_[3], bd_addr_[4], bd_addr_[5]);
    return String(buf);
}
