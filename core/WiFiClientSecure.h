#ifndef AC79_CORE_WIFICLIENTSECURE_H
#define AC79_CORE_WIFICLIENTSECURE_H

#include "Client.h"
#include "IPAddress.h"
#include <stddef.h>
#include <stdint.h>

/**
 * Standard Arduino TLS 1.2 Client backed by upstream mbedTLS v2.28 + lwIP.
 */
class WiFiClientSecure : public Client {
public:
    WiFiClientSecure() = default;
    ~WiFiClientSecure() override;

    WiFiClientSecure(const WiFiClientSecure &) = delete;
    WiFiClientSecure &operator=(const WiFiClientSecure &) = delete;

    void setCACert(const char *rootCA);
    void setInsecure(void);
    void setTimeout(uint32_t seconds);
    void setSocketTimeout(uint32_t timeout_ms);
    void setHandshakeTimeout(uint32_t timeout_ms);
    int lastError(char *buf = nullptr, size_t size = 0U) const;

    int connect(IPAddress ip, uint16_t port) override;
    int connect(const char *host, uint16_t port) override;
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

    int fd(void) const { return fd_; }

private:
    struct TlsState;

    int fd_ = -1;
    int peek_char_ = -1;
    bool rx_eof_ = false;
    bool insecure_ = false;
    const char *ca_cert_ = nullptr;
    uint32_t socket_timeout_ms_ = 8000U;
    uint32_t handshake_timeout_ms_ = 12000U;
    int last_err_ = 0;
    TlsState *tls_ = nullptr;

    bool startTlsHandshake(const char *sni_host);
};

#endif /* AC79_CORE_WIFICLIENTSECURE_H */
