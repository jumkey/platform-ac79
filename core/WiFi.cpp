#include "WiFi.h"
#include "Arduino.h"
#include "board.h"
#include "osal.h"
#include "wifi_netif.h"
#include "lwip/api.h"
#include "lwip/dns.h"
#include "lwip/ip4_addr.h"
#include "lwip/sockets.h"

/* Prevent LWIP_COMPAT_SOCKETS macros from colliding with C++ method names. */
#undef accept
#undef bind
#undef shutdown
#undef getpeername
#undef getsockname
#undef setsockopt
#undef getsockopt
#undef close
#undef connect
#undef listen
#undef recv
#undef recvfrom
#undef send
#undef sendto
#undef socket
#undef select
#undef ioctl
#undef ioctlsocket
#undef fcntl
#undef read
#undef write

#include <cstdio>
#include <cstring>

extern "C" {
enum WIFI_MODE {
    STA_MODE = 1,
    AP_MODE,
    P2P_MODE,
    SMP_CFG_MODE,
    MP_TEST_MODE,
    NONE_MODE,
};

enum WIFI_EVENT {
    WIFI_EVENT_MODULE_INIT = 0,
    WIFI_EVENT_MODULE_START = 1,
    WIFI_EVENT_MODULE_STOP = 2,
    WIFI_EVENT_MODULE_START_ERR = 3,
    WIFI_EVENT_AP_START = 4,
    WIFI_EVENT_AP_STOP = 5,
    WIFI_EVENT_STA_START = 6,
    WIFI_EVENT_STA_STOP = 7,
    WIFI_EVENT_STA_SCAN_COMPLETED = 8,
    WIFI_EVENT_STA_CONNECT_SUCC = 9,
    WIFI_EVENT_STA_CONNECT_TIMEOUT_NOT_FOUND_SSID = 10,
    WIFI_EVENT_STA_CONNECT_ASSOCIAT_FAIL = 11,
    WIFI_EVENT_STA_CONNECT_ASSOCIAT_TIMEOUT = 12,
    WIFI_EVENT_STA_DISCONNECT = 13,
    WIFI_EVENT_STA_NETWORK_STACK_DHCP_SUCC = 18,
    WIFI_EVENT_STA_NETWORK_STACK_DHCP_TIMEOUT = 19,
};

struct wifi_store_info {
    enum WIFI_MODE mode;
    u8 pwd[2][64];
    u8 ssid[2][33];
    int p2p_role;
    u8 sta_cnt;
    u8 connect_best_network;
} __attribute__((packed));

struct wifi_scan_ssid_info {
    unsigned char ssid_len;
    char ssid[33];
    unsigned char mac_addr[6];
    char rssi;
    char snr;
    char rssi_db;
    char rssi_rsv;
    char channel_number;
    unsigned char SignalStrength;
    unsigned char SignalQuality;
    unsigned char SupportedRates[16];
    unsigned char auth_mode;
};

void wifi_set_event_callback(int (*cb)(void *, enum WIFI_EVENT));
void wifi_set_sta_connect_timeout(int sec);
int wifi_set_default_mode(struct wifi_store_info *parm, char force, char store);
int wifi_on(void);
int wifi_off(void);
int wifi_is_on(void);
int wifi_enter_sta_mode(char *sta_ssid, char *sta_pwd);
int wifi_enter_ap_mode(char *ap_ssid, char *ap_pwd);
int wifi_get_mac(unsigned char *mac);
char wifi_get_rssi(void);
u32 wifi_get_channel(void);
void wifi_get_bssid(u8 bssid[6]);
int wifi_scan_req(void);
struct wifi_scan_ssid_info *wifi_get_scan_result(u32 *ssid_cnt);
void wifi_clear_scan_result(void);
}

WiFiClass WiFi;

static char s_sta_ssid[33];
static char s_sta_pwd[64];
static char s_ap_ssid[33];
static char s_ap_pwd[64];
static volatile int s_wifi_started = 0;
static volatile bool s_auto_reconnect = true;
static volatile bool s_ap_active = false;
static volatile bool s_ap_started_event = false;
static volatile bool s_scan_pending = false;
static volatile wl_status_t s_wifi_status = WL_DISCONNECTED;

enum { MAX_SCAN_RESULTS = 16 };
struct CachedScanAp {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;
    uint8_t auth_mode;
};
static CachedScanAp s_scan_aps[MAX_SCAN_RESULTS];
static int16_t s_scan_count = 0;

static void cache_scan_results(void)
{
    u32 cnt = 0U;
    struct wifi_scan_ssid_info *list = wifi_get_scan_result(&cnt);
    s_scan_count = 0;
    if (list != nullptr && cnt > 0U) {
        u32 take = (cnt > MAX_SCAN_RESULTS) ? MAX_SCAN_RESULTS : cnt;
        for (u32 i = 0U; i < take; i++) {
            size_t slen = (list[i].ssid_len < 32U) ? (size_t)list[i].ssid_len : 32U;
            std::memcpy(s_scan_aps[i].ssid, list[i].ssid, slen);
            s_scan_aps[i].ssid[slen] = '\0';
            s_scan_aps[i].rssi = (int8_t)list[i].rssi;
            s_scan_aps[i].channel = (uint8_t)list[i].channel_number;
            s_scan_aps[i].auth_mode = list[i].auth_mode;
        }
        s_scan_count = (int16_t)take;
    }
    wifi_clear_scan_result();
    s_scan_pending = false;
}

static int core_wifi_event_cb(void *network_ctx, enum WIFI_EVENT event)
{
    (void)network_ctx;
    switch (event) {
    case WIFI_EVENT_MODULE_INIT: {
        struct wifi_store_info parm;
        std::memset(&parm, 0, sizeof(parm));
        if (s_ap_active && s_ap_ssid[0] != '\0') {
            parm.mode = AP_MODE;
            std::strncpy((char *)parm.ssid[0], s_ap_ssid, sizeof(parm.ssid[0]) - 1U);
            std::strncpy((char *)parm.pwd[0], s_ap_pwd, sizeof(parm.pwd[0]) - 1U);
        } else {
            parm.mode = STA_MODE;
            std::strncpy((char *)parm.ssid[0], s_sta_ssid, sizeof(parm.ssid[0]) - 1U);
            std::strncpy((char *)parm.pwd[0], s_sta_pwd, sizeof(parm.pwd[0]) - 1U);
        }
        wifi_set_default_mode(&parm, 1, 0);
        break;
    }
    case WIFI_EVENT_STA_SCAN_COMPLETED:
        cache_scan_results();
        break;
    case WIFI_EVENT_STA_CONNECT_SUCC:
        s_wifi_status = WL_CONNECTED;
        break;
    case WIFI_EVENT_STA_CONNECT_TIMEOUT_NOT_FOUND_SSID:
        s_wifi_status = WL_NO_SSID_AVAIL;
        break;
    case WIFI_EVENT_STA_CONNECT_ASSOCIAT_FAIL:
    case WIFI_EVENT_STA_CONNECT_ASSOCIAT_TIMEOUT:
        s_wifi_status = WL_CONNECT_FAILED;
        break;
    case WIFI_EVENT_STA_DISCONNECT:
        s_wifi_status = WL_DISCONNECTED;
        break;
    case WIFI_EVENT_AP_START:
        s_ap_active = true;
        s_ap_started_event = true;
        break;
    case WIFI_EVENT_AP_STOP:
        s_ap_active = false;
        s_ap_started_event = false;
        break;
    default:
        break;
    }
    return 0;
}

wl_status_t WiFiClass::begin(const char *ssid, const char *password, uint32_t timeout_ms)
{
    if (ssid == nullptr || ssid[0] == '\0') {
        s_wifi_status = WL_CONNECT_FAILED;
        return s_wifi_status;
    }

    if (s_ap_active) {
        dhcps_uninit();
    }
    s_ap_active = false;
    s_ap_started_event = false;
    std::memset(s_sta_ssid, 0, sizeof(s_sta_ssid));
    std::memset(s_sta_pwd, 0, sizeof(s_sta_pwd));
    std::strncpy(s_sta_ssid, ssid, sizeof(s_sta_ssid) - 1U);
    if (password != nullptr) {
        std::strncpy(s_sta_pwd, password, sizeof(s_sta_pwd) - 1U);
    }

    s_wifi_status = WL_IDLE_STATUS;
    wifi_set_sta_connect_timeout((int)((timeout_ms + 999U) / 1000U));
    wifi_set_event_callback(core_wifi_event_cb);

    if (!s_wifi_started) {
        delay(100);
        if (wifi_on() != 0) {
            s_wifi_status = WL_CONNECT_FAILED;
            return s_wifi_status;
        }
        s_wifi_started = 1;
    } else {
        (void)wifi_enter_sta_mode(s_sta_ssid, s_sta_pwd);
    }

    uint32_t start = millis();
    uint32_t conn_since = 0U;
    int renewed = 0;
    while ((uint32_t)(millis() - start) < timeout_ms) {
        if (s_wifi_status == WL_CONNECTED) {
            if (conn_since == 0U) {
                conn_since = millis();
            }
            if (!renewed && !wifi_netif_is_bound() && (uint32_t)(millis() - conn_since) > 2000U) {
                lwip_renew(1U, 1U);
                renewed = 1;
            }
            if (wifi_netif_is_bound()) {
                return WL_CONNECTED;
            }
        }
        delay(100);
    }

    if (wifi_netif_is_bound()) {
        s_wifi_status = WL_CONNECTED;
        return WL_CONNECTED;
    }
    if (s_wifi_status == WL_IDLE_STATUS) {
        s_wifi_status = WL_CONNECT_FAILED;
    }
    return s_wifi_status;
}

bool WiFiClass::disconnect(bool wifioff)
{
    s_wifi_status = WL_DISCONNECTED;
    if (wifioff && s_wifi_started) {
        (void)wifi_off();
        s_wifi_started = 0;
        s_ap_active = false;
    }
    return true;
}

bool WiFiClass::reconnect(uint32_t timeout_ms)
{
    if (s_sta_ssid[0] == '\0') {
        return false;
    }
    return begin(s_sta_ssid, s_sta_pwd, timeout_ms) == WL_CONNECTED;
}

void WiFiClass::setAutoReconnect(bool autoReconnect)
{
    s_auto_reconnect = autoReconnect;
}

bool WiFiClass::getAutoReconnect(void) const
{
    return s_auto_reconnect;
}

String WiFiClass::SSID(void) const
{
    return String(s_sta_ssid);
}

int32_t WiFiClass::RSSI(void) const
{
    if (!isConnected()) {
        return 0;
    }
    return (int32_t)(int8_t)wifi_get_rssi();
}

int32_t WiFiClass::channel(void) const
{
    if (!s_wifi_started) {
        return 0;
    }
    return (int32_t)wifi_get_channel();
}

String WiFiClass::BSSIDstr(void) const
{
    uint8_t bssid[6] = {0};
    if (isConnected()) {
        wifi_get_bssid(bssid);
    }
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
    return String(buf);
}

int16_t WiFiClass::scanNetworks(uint32_t timeout_ms)
{
    if (!s_wifi_started) {
        wifi_set_event_callback(core_wifi_event_cb);
        if (wifi_on() != 0) {
            return -1;
        }
        s_wifi_started = 1;
        delay(200);
    }

    s_scan_count = 0;
    s_scan_pending = true;
    if (wifi_scan_req() != 0) {
        s_scan_pending = false;
        return -1;
    }

    uint32_t start = millis();
    while (s_scan_pending && (uint32_t)(millis() - start) < timeout_ms) {
        delay(50);
    }
    if (s_scan_pending) {
        cache_scan_results();
    }
    return s_scan_count;
}

int16_t WiFiClass::scanComplete(void) const
{
    return s_scan_pending ? -1 : s_scan_count;
}

void WiFiClass::scanDelete(void)
{
    s_scan_count = 0;
    std::memset(s_scan_aps, 0, sizeof(s_scan_aps));
}

String WiFiClass::SSID(uint8_t networkItem) const
{
    if (networkItem >= (uint8_t)s_scan_count) {
        return String();
    }
    return String(s_scan_aps[networkItem].ssid);
}

int32_t WiFiClass::RSSI(uint8_t networkItem) const
{
    if (networkItem >= (uint8_t)s_scan_count) {
        return 0;
    }
    return (int32_t)s_scan_aps[networkItem].rssi;
}

int32_t WiFiClass::channel(uint8_t networkItem) const
{
    if (networkItem >= (uint8_t)s_scan_count) {
        return 0;
    }
    return (int32_t)s_scan_aps[networkItem].channel;
}

uint8_t WiFiClass::encryptionType(uint8_t networkItem) const
{
    if (networkItem >= (uint8_t)s_scan_count) {
        return WIFI_AUTH_OPEN;
    }
    return s_scan_aps[networkItem].auth_mode;
}

bool WiFiClass::softAP(const char *ssid, const char *password)
{
    if (ssid == nullptr || ssid[0] == '\0' || std::strlen(ssid) > 32U) {
        return false;
    }
    if (password != nullptr && password[0] != '\0') {
        size_t plen = std::strlen(password);
        if (plen < 8U || plen > 63U) {
            return false;
        }
    }

    std::memset(s_ap_ssid, 0, sizeof(s_ap_ssid));
    std::memset(s_ap_pwd, 0, sizeof(s_ap_pwd));
    std::strncpy(s_ap_ssid, ssid, sizeof(s_ap_ssid) - 1U);
    if (password != nullptr) {
        std::strncpy(s_ap_pwd, password, sizeof(s_ap_pwd) - 1U);
    }

    s_ap_active = true;
    s_ap_started_event = false;
    s_wifi_status = WL_DISCONNECTED;
    wifi_set_event_callback(core_wifi_event_cb);

    if (!s_wifi_started) {
        delay(100);
        if (wifi_on() != 0) {
            s_ap_active = false;
            return false;
        }
        s_wifi_started = 1;
    } else if (wifi_enter_ap_mode(s_ap_ssid, s_ap_pwd) != 0) {
        s_ap_active = false;
        return false;
    }

    uint32_t target_ip = (uint32_t)IPAddress(192, 168, 1, 1);
    uint32_t start = millis();
    while (!s_ap_started_event && localIPv4() != target_ip &&
           (uint32_t)(millis() - start) < 3000U) {
        delay(50);
    }

    if (localIPv4() != target_ip) {
        wifi_netif_set_ap_ip();
    }
    dhcps_init(1U);
    return true;
}

bool WiFiClass::softAPdisconnect(bool wifioff)
{
    dhcps_uninit();
    wifi_netif_clear_ip();
    s_ap_active = false;
    s_ap_started_event = false;
    if (wifioff && s_wifi_started) {
        (void)wifi_off();
        s_wifi_started = 0;
    }
    return true;
}

IPAddress WiFiClass::softAPIP(void) const
{
    uint32_t ip = localIPv4();
    if (ip != 0U) {
        return IPAddress(ip);
    }
    return IPAddress(192, 168, 1, 1);
}

bool WiFiClass::isSoftAPActive(void) const
{
    return s_ap_active;
}

String WiFiClass::macAddress(void) const
{
    uint8_t mac[6] = {0};
    macAddress(mac);
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return String(buf);
}

wl_status_t WiFiClass::status(void) const
{
    if (s_ap_active) {
        return WL_DISCONNECTED;
    }
    if (wifi_netif_is_bound()) {
        return WL_CONNECTED;
    }
    return s_wifi_status;
}

bool WiFiClass::isConnected(void) const
{
    if (s_ap_active) {
        return false;
    }
    return wifi_netif_is_bound() != 0;
}

IPAddress WiFiClass::localIP(void) const { return IPAddress(localIPv4()); }
IPAddress WiFiClass::gatewayIP(void) const { return IPAddress(gatewayIPv4()); }
IPAddress WiFiClass::dnsIP(void) const { return IPAddress(dnsIPv4()); }

IPAddress WiFiClass::subnetMask(void) const
{
    uint32_t ip = 0U, mask = 0U, gw = 0U;
    if (wifi_netif_get_ip_info(&ip, &mask, &gw) == 0) {
        return IPAddress(mask);
    }
    return IPAddress(0U);
}

uint32_t WiFiClass::localIPv4(void) const
{
    uint32_t ip = 0U, mask = 0U, gw = 0U;
    if (wifi_netif_get_ip_info(&ip, &mask, &gw) == 0) {
        return ip;
    }
    return 0U;
}

uint32_t WiFiClass::gatewayIPv4(void) const
{
    uint32_t ip = 0U, mask = 0U, gw = 0U;
    if (wifi_netif_get_ip_info(&ip, &mask, &gw) == 0) {
        return gw;
    }
    return 0U;
}

uint32_t WiFiClass::dnsIPv4(void) const
{
    const ip_addr_t *srv = dns_getserver(0U);
    if (srv != nullptr) {
        uint32_t ip = ip4_addr_get_u32(ip_2_ip4(srv));
        if (ip != 0U) {
            return ip;
        }
    }
    return gatewayIPv4();
}

bool WiFiClass::localIP(char *buf, size_t len) const
{
    if (buf == nullptr || len == 0U) {
        return false;
    }
    uint32_t ip = localIPv4();
    if (ip == 0U) {
        buf[0] = '\0';
        return false;
    }
    std::snprintf(buf, len, "%u.%u.%u.%u",
                  (unsigned)(ip & 0xffU),
                  (unsigned)((ip >> 8) & 0xffU),
                  (unsigned)((ip >> 16) & 0xffU),
                  (unsigned)((ip >> 24) & 0xffU));
    return true;
}

void WiFiClass::macAddress(uint8_t mac[6]) const
{
    if (mac != nullptr) {
        std::memset(mac, 0, 6U);
        if (s_wifi_started) {
            wifi_get_mac(mac);
        }
        if ((mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0U) {
            ac79_get_device_mac(mac);
        }
    }
}

bool WiFiClass::hostByName(const char *host, uint32_t *out_ipv4) const
{
    if (host == nullptr || out_ipv4 == nullptr) {
        return false;
    }
    ip4_addr_t addr4;
    if (ip4addr_aton(host, &addr4) != 0) {
        *out_ipv4 = ip4_addr_get_u32(&addr4);
        return true;
    }
    ip_addr_t resolved;
    std::memset(&resolved, 0, sizeof(resolved));
    if (netconn_gethostbyname(host, &resolved) != ERR_OK) {
        return false;
    }
    *out_ipv4 = ip4_addr_get_u32(ip_2_ip4(&resolved));
    return (*out_ipv4 != 0U);
}

bool WiFiClass::hostByName(const char *host, IPAddress &out_ip) const
{
    uint32_t ipv4 = 0U;
    if (!hostByName(host, &ipv4)) {
        return false;
    }
    out_ip = ipv4;
    return true;
}

static void apply_socket_timeouts(int fd, uint32_t timeout_ms)
{
    struct timeval tv;
    tv.tv_sec = (long)(timeout_ms / 1000U);
    tv.tv_usec = (long)((timeout_ms % 1000U) * 1000U);
    lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

WiFiClient::WiFiClient(int accepted_fd)
    : fd_(accepted_fd)
{
    if (fd_ >= 0) {
        apply_socket_timeouts(fd_, socket_timeout_ms_);
    }
}

WiFiClient::~WiFiClient()
{
    stop();
}

WiFiClient::WiFiClient(WiFiClient &&other) noexcept
    : fd_(other.fd_),
      peek_char_(other.peek_char_),
      rx_eof_(other.rx_eof_),
      socket_timeout_ms_(other.socket_timeout_ms_)
{
    other.fd_ = -1;
    other.peek_char_ = -1;
    other.rx_eof_ = false;
}

WiFiClient &WiFiClient::operator=(WiFiClient &&other) noexcept
{
    if (this != &other) {
        stop();
        fd_ = other.fd_;
        peek_char_ = other.peek_char_;
        rx_eof_ = other.rx_eof_;
        socket_timeout_ms_ = other.socket_timeout_ms_;
        other.fd_ = -1;
        other.peek_char_ = -1;
        other.rx_eof_ = false;
    }
    return *this;
}

void WiFiClient::setSocketTimeout(uint32_t timeout_ms)
{
    socket_timeout_ms_ = timeout_ms;
    if (fd_ >= 0) {
        apply_socket_timeouts(fd_, socket_timeout_ms_);
    }
}

int WiFiClient::connect(IPAddress ip, uint16_t port)
{
    return connect((uint32_t)ip, port, socket_timeout_ms_) ? 1 : 0;
}

int WiFiClient::connect(const char *host, uint16_t port)
{
    return connect(host, port, socket_timeout_ms_) ? 1 : 0;
}

bool WiFiClient::connect(uint32_t ipv4, uint16_t port, uint32_t timeout_ms)
{
    stop();
    socket_timeout_ms_ = timeout_ms;
    int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    apply_socket_timeouts(fd, socket_timeout_ms_);

    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = lwip_htons(port);
    sa.sin_addr.s_addr = ipv4;

    if (lwip_connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        lwip_close(fd);
        return false;
    }
    fd_ = fd;
    rx_eof_ = false;
    peek_char_ = -1;
    return true;
}

bool WiFiClient::connect(const char *host, uint16_t port, uint32_t timeout_ms)
{
    uint32_t ipv4 = 0U;
    if (!WiFi.hostByName(host, &ipv4)) {
        return false;
    }
    return connect(ipv4, port, timeout_ms);
}

size_t WiFiClient::write(uint8_t b)
{
    return write(&b, 1U);
}

size_t WiFiClient::write(const uint8_t *buf, size_t size)
{
    return write(static_cast<const void *>(buf), size);
}

size_t WiFiClient::write(const void *buf, size_t len)
{
    if (fd_ < 0 || buf == nullptr || len == 0U) {
        return 0U;
    }
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    size_t sent = 0U;
    while (sent < len) {
        int n = lwip_send(fd_, p + sent, len - sent, 0);
        if (n <= 0) {
            break;
        }
        sent += (size_t)n;
    }
    return sent;
}

int WiFiClient::available(void)
{
    if (fd_ < 0) {
        return (peek_char_ >= 0) ? 1 : 0;
    }
    unsigned long pending = 0UL;
    if (lwip_ioctl(fd_, FIONREAD, &pending) != 0) {
        pending = 0UL;
    }
    return (int)pending + ((peek_char_ >= 0) ? 1 : 0);
}

int WiFiClient::peek(void)
{
    if (peek_char_ >= 0) {
        return peek_char_;
    }
    uint8_t b = 0U;
    int n = read(&b, 1U);
    if (n == 1) {
        peek_char_ = (int)b;
        return peek_char_;
    }
    return -1;
}

int WiFiClient::read(uint8_t *buf, size_t max_len)
{
    if (buf == nullptr || max_len == 0U) {
        return 0;
    }
    size_t got = 0U;
    if (peek_char_ >= 0) {
        buf[got++] = (uint8_t)peek_char_;
        peek_char_ = -1;
    }
    if (got < max_len && fd_ >= 0) {
        int n = lwip_recv(fd_, buf + got, max_len - got, 0);
        if (n > 0) {
            got += (size_t)n;
        } else if (n == 0) {
            rx_eof_ = true;
        }
    }
    return (got > 0U) ? (int)got : -1;
}

int WiFiClient::read(void)
{
    uint8_t b = 0U;
    return (read(&b, 1U) == 1) ? (int)b : -1;
}

void WiFiClient::flush(void)
{
}

void WiFiClient::stop(void)
{
    if (fd_ >= 0) {
        lwip_close(fd_);
        fd_ = -1;
    }
    peek_char_ = -1;
    rx_eof_ = true;
}

uint8_t WiFiClient::connected(void)
{
    if (fd_ < 0) {
        return 0U;
    }
    if (rx_eof_ && available() <= 0) {
        return 0U;
    }
    return 1U;
}

WiFiClient::operator bool()
{
    return fd_ >= 0;
}

/* ==================== WiFiUDP ==================== */

WiFiUDP::~WiFiUDP()
{
    stop();
}

uint8_t WiFiUDP::begin(uint16_t port)
{
    stop();
    int fd = lwip_socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return 0U;
    }

    int opt = 1;
    lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = lwip_htons(port);
    sa.sin_addr.s_addr = 0U;
    if (lwip_bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        lwip_close(fd);
        return 0U;
    }

    unsigned long nb = 1UL;
    lwip_ioctl(fd, FIONBIO, &nb);
    fd_ = fd;
    return 1U;
}

void WiFiUDP::stop(void)
{
    if (fd_ >= 0) {
        lwip_close(fd_);
        fd_ = -1;
    }
    tx_len_ = 0U;
    rx_len_ = 0U;
    rx_pos_ = 0U;
}

int WiFiUDP::beginPacket(IPAddress ip, uint16_t port)
{
    if (fd_ < 0) {
        if (!begin(0U)) {
            return 0;
        }
    }
    tx_ip_ = (uint32_t)ip;
    tx_port_ = port;
    tx_len_ = 0U;
    return 1;
}

int WiFiUDP::beginPacket(const char *host, uint16_t port)
{
    uint32_t ipv4 = 0U;
    if (!WiFi.hostByName(host, &ipv4)) {
        return 0;
    }
    return beginPacket(IPAddress(ipv4), port);
}

size_t WiFiUDP::write(uint8_t b)
{
    return write(&b, 1U);
}

size_t WiFiUDP::write(const uint8_t *buffer, size_t size)
{
    if (buffer == nullptr || tx_len_ >= UDP_BUF_MAX) {
        return 0U;
    }
    size_t room = (size_t)UDP_BUF_MAX - tx_len_;
    size_t take = (size < room) ? size : room;
    std::memcpy(tx_buf_ + tx_len_, buffer, take);
    tx_len_ = (uint16_t)(tx_len_ + take);
    return take;
}

int WiFiUDP::endPacket(void)
{
    if (fd_ < 0 || tx_port_ == 0U) {
        return 0;
    }
    struct sockaddr_in dst;
    std::memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = lwip_htons(tx_port_);
    dst.sin_addr.s_addr = tx_ip_;
    int sent = lwip_sendto(fd_, tx_buf_, tx_len_, 0, (struct sockaddr *)&dst, sizeof(dst));
    int ok = (sent == (int)tx_len_) ? 1 : 0;
    tx_len_ = 0U;
    return ok;
}

int WiFiUDP::parsePacket(void)
{
    if (fd_ < 0) {
        return 0;
    }
    rx_len_ = 0U;
    rx_pos_ = 0U;
    struct sockaddr_in from;
    socklen_t fromlen = sizeof(from);
    int n = lwip_recvfrom(fd_, rx_buf_, UDP_BUF_MAX, 0, (struct sockaddr *)&from, &fromlen);
    if (n <= 0) {
        return 0;
    }
    rx_ip_ = from.sin_addr.s_addr;
    rx_port_ = lwip_ntohs(from.sin_port);
    rx_len_ = (uint16_t)n;
    return n;
}

int WiFiUDP::available(void)
{
    return (int)(rx_len_ - rx_pos_);
}

int WiFiUDP::read(void)
{
    if (rx_pos_ >= rx_len_) {
        return -1;
    }
    return (int)rx_buf_[rx_pos_++];
}

int WiFiUDP::read(unsigned char *buffer, size_t len)
{
    if (buffer == nullptr || rx_pos_ >= rx_len_) {
        return 0;
    }
    size_t avail = (size_t)(rx_len_ - rx_pos_);
    size_t take = (len < avail) ? len : avail;
    std::memcpy(buffer, rx_buf_ + rx_pos_, take);
    rx_pos_ = (uint16_t)(rx_pos_ + take);
    return (int)take;
}

int WiFiUDP::read(char *buffer, size_t len)
{
    return read(reinterpret_cast<unsigned char *>(buffer), len);
}

int WiFiUDP::peek(void)
{
    return (rx_pos_ < rx_len_) ? (int)rx_buf_[rx_pos_] : -1;
}

void WiFiUDP::flush(void)
{
    rx_pos_ = rx_len_;
}

IPAddress WiFiUDP::remoteIP(void) { return IPAddress(rx_ip_); }
uint16_t WiFiUDP::remotePort(void) { return rx_port_; }

/* ==================== WiFiServer ==================== */

WiFiServer::WiFiServer(uint16_t port)
    : port_(port)
{
}

WiFiServer::~WiFiServer()
{
    stop();
}

void WiFiServer::begin()
{
    stop();
    int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return;
    }
    int opt = 1;
    lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = lwip_htons(port_);
    sa.sin_addr.s_addr = 0U;

    if (lwip_bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || lwip_listen(fd, 4) != 0) {
        lwip_close(fd);
        return;
    }
    unsigned long nb = 1UL;
    lwip_ioctl(fd, FIONBIO, &nb);
    listen_fd_ = fd;
}

WiFiClient WiFiServer::available()
{
    if (listen_fd_ < 0) {
        return WiFiClient();
    }
    struct sockaddr_in peer;
    socklen_t len = sizeof(peer);
    int cfd = lwip_accept(listen_fd_, (struct sockaddr *)&peer, &len);
    return (cfd >= 0) ? WiFiClient(cfd) : WiFiClient();
}

void WiFiServer::stop()
{
    if (listen_fd_ >= 0) {
        lwip_close(listen_fd_);
        listen_fd_ = -1;
    }
}

size_t WiFiServer::write(uint8_t b)
{
    (void)b;
    return 0U;
}

size_t WiFiServer::write(const uint8_t *buf, size_t size)
{
    (void)buf;
    (void)size;
    return 0U;
}
