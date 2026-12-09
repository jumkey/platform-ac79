#ifndef AC79_CORE_WIFI_H
#define AC79_CORE_WIFI_H

#include "Client.h"
#include "IPAddress.h"
#include "Server.h"
#include "Udp.h"
#include "WString.h"
#include <stddef.h>
#include <stdint.h>

enum wl_status_t {
    WL_IDLE_STATUS = 0,
    WL_NO_SSID_AVAIL,
    WL_CONNECTED,
    WL_CONNECT_FAILED,
    WL_DISCONNECTED,
};

enum wifi_auth_mode_t {
    WIFI_AUTH_OPEN = 0,
    WIFI_AUTH_WEP,
    WIFI_AUTH_WAPI,
    WIFI_AUTH_WPA_PSK,
    WIFI_AUTH_WPA2_PSK,
    WIFI_AUTH_WPA_WPA2_PSK,
    WIFI_AUTH_WPA3_PSK,
    WIFI_AUTH_WPA2_WPA3_PSK,
    WIFI_AUTH_MAX
};

/**
 * Arduino-style Wi-Fi controller built on wl_wifi_sta + lwIP.
 * Supports STA connect/disconnect/reconnect, RSSI, network scanning, and SoftAP.
 */
class WiFiClass {
public:
    wl_status_t begin(const char *ssid, const char *password, uint32_t timeout_ms = 30000U);
    bool disconnect(bool wifioff = false);
    bool reconnect(uint32_t timeout_ms = 15000U);
    void setAutoReconnect(bool autoReconnect);
    bool getAutoReconnect(void) const;

    wl_status_t status(void) const;
    bool isConnected(void) const;

    /* STA diagnostics */
    String SSID(void) const;
    int32_t RSSI(void) const;
    int32_t channel(void) const;
    String BSSIDstr(void) const;

    /* Network scanning */
    int16_t scanNetworks(uint32_t timeout_ms = 5000U);
    int16_t scanComplete(void) const;
    void scanDelete(void);
    String SSID(uint8_t networkItem) const;
    int32_t RSSI(uint8_t networkItem) const;
    int32_t channel(uint8_t networkItem) const;
    uint8_t encryptionType(uint8_t networkItem) const;

    /* SoftAP */
    bool softAP(const char *ssid, const char *password = nullptr);
    bool softAPdisconnect(bool wifioff = false);
    IPAddress softAPIP(void) const;
    bool isSoftAPActive(void) const;

    /* IP & DNS */
    IPAddress localIP(void) const;
    IPAddress subnetMask(void) const;
    IPAddress gatewayIP(void) const;
    IPAddress dnsIP(void) const;

    uint32_t localIPv4(void) const;
    uint32_t gatewayIPv4(void) const;
    uint32_t dnsIPv4(void) const;
    bool localIP(char *buf, size_t len) const;

    void macAddress(uint8_t mac[6]) const;
    String macAddress(void) const;
    bool hostByName(const char *host, IPAddress &out_ip) const;
    bool hostByName(const char *host, uint32_t *out_ipv4) const;
};

/**
 * Arduino Client-compatible TCP socket backed by lwIP.
 */
class WiFiClient : public Client {
public:
    WiFiClient() = default;
    explicit WiFiClient(int accepted_fd);
    ~WiFiClient() override;

    WiFiClient(WiFiClient &&other) noexcept;
    WiFiClient &operator=(WiFiClient &&other) noexcept;
    WiFiClient(const WiFiClient &) = delete;
    WiFiClient &operator=(const WiFiClient &) = delete;

    int connect(IPAddress ip, uint16_t port) override;
    int connect(const char *host, uint16_t port) override;
    bool connect(uint32_t ipv4, uint16_t port, uint32_t timeout_ms);
    bool connect(const char *host, uint16_t port, uint32_t timeout_ms);

    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buf, size_t size) override;
    size_t write(const void *buf, size_t len);
    using Print::write;

    int available(void) override;
    int read(void) override;
    int read(uint8_t *buf, size_t size) override;
    int peek(void) override;
    void flush(void) override;
    void stop(void) override;
    uint8_t connected(void) override;
    operator bool() override;

    void setSocketTimeout(uint32_t timeout_ms);

private:
    int fd_ = -1;
    int peek_char_ = -1;
    bool rx_eof_ = false;
    uint32_t socket_timeout_ms_ = 5000U;
};

/**
 * Arduino UDP-compatible datagram socket backed by lwIP.
 */
class WiFiUDP : public UDP {
public:
    WiFiUDP() = default;
    ~WiFiUDP() override;

    WiFiUDP(const WiFiUDP &) = delete;
    WiFiUDP &operator=(const WiFiUDP &) = delete;

    uint8_t begin(uint16_t port) override;
    void stop(void) override;
    int beginPacket(IPAddress ip, uint16_t port) override;
    int beginPacket(const char *host, uint16_t port) override;
    int endPacket(void) override;
    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buffer, size_t size) override;
    using Print::write;

    int parsePacket(void) override;
    int available(void) override;
    int read(void) override;
    int read(unsigned char *buffer, size_t len) override;
    int read(char *buffer, size_t len) override;
    int peek(void) override;
    void flush(void) override;
    IPAddress remoteIP(void) override;
    uint16_t remotePort(void) override;

private:
    enum { UDP_BUF_MAX = 1472 };
    int fd_ = -1;
    uint32_t tx_ip_ = 0U;
    uint16_t tx_port_ = 0U;
    uint16_t tx_len_ = 0U;
    uint8_t tx_buf_[UDP_BUF_MAX];

    uint32_t rx_ip_ = 0U;
    uint16_t rx_port_ = 0U;
    uint16_t rx_len_ = 0U;
    uint16_t rx_pos_ = 0U;
    uint8_t rx_buf_[UDP_BUF_MAX];
};

/**
 * Arduino Server-compatible non-blocking TCP listener backed by lwIP.
 */
class WiFiServer : public Server {
public:
    explicit WiFiServer(uint16_t port = 80U);
    ~WiFiServer() override;

    WiFiServer(const WiFiServer &) = delete;
    WiFiServer &operator=(const WiFiServer &) = delete;

    void setPort(uint16_t port) { port_ = port; }
    void begin() override;
    WiFiClient available();
    WiFiClient accept() { return available(); }
    void stop();
    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buf, size_t size) override;
    using Print::write;
    explicit operator bool() const { return listen_fd_ >= 0; }

private:
    uint16_t port_;
    int listen_fd_ = -1;
};

extern WiFiClass WiFi;

#endif /* AC79_CORE_WIFI_H */
