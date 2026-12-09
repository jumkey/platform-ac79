#ifndef AC79_CORE_WEBSOCKETCLIENT_H
#define AC79_CORE_WEBSOCKETCLIENT_H

#include "WString.h"
#include <stddef.h>
#include <stdint.h>

class Client;
class WiFiClient;
class WiFiClientSecure;

enum WebSocketOpcode {
    WS_OP_CONT   = 0x0U,
    WS_OP_TEXT   = 0x1U,
    WS_OP_BINARY = 0x2U,
    WS_OP_CLOSE  = 0x8U,
    WS_OP_PING   = 0x9U,
    WS_OP_PONG   = 0xAU,
};

/**
 * RFC 6455 WebSocket client supporting ws:// and wss:// with custom Upgrade headers.
 */
class WebSocketClient {
public:
    WebSocketClient() = default;
    ~WebSocketClient();

    WebSocketClient(const WebSocketClient &) = delete;
    WebSocketClient &operator=(const WebSocketClient &) = delete;

    void setHeader(const char *name, const char *value);
    void clearHeaders(void);
    void setInsecure(bool insecure = true);
    void setCACert(const char *rootCA);
    void setTimeout(uint32_t timeout_ms);

    bool connect(const char *url);
    bool connect(const String &url) { return connect(url.c_str()); }
    bool isConnected(void);
    void close(uint16_t code = 1000U);

    bool sendText(const char *text, size_t len);
    bool sendText(const String &text);
    bool sendBinary(const uint8_t *data, size_t len);
    bool sendPing(const uint8_t *data = nullptr, size_t len = 0U);

    /*
     * Wait up to timeout_ms for a complete TEXT or BINARY message.
     * Automatically replies to PING frames and handles CLOSE frames.
     * Returns 1 on message, 0 on timeout, -1 on close/error.
     */
    int readMessage(uint8_t *opcode_out, uint8_t *buf, size_t buf_cap,
                    size_t *out_len, uint32_t timeout_ms = 5000U);

private:
    enum { MAX_HEADERS = 10 };
    struct HeaderEntry {
        String name;
        String value;
    };

    HeaderEntry headers_[MAX_HEADERS];
    size_t header_count_ = 0U;
    bool insecure_ = false;
    const char *ca_cert_ = nullptr;
    uint32_t timeout_ms_ = 8000U;

    WiFiClient *tcp_ = nullptr;
    WiFiClientSecure *tls_ = nullptr;
    Client *client_ = nullptr;
    bool connected_ = false;

    bool sendFrame(uint8_t opcode, const uint8_t *data, size_t len);
    bool readExact(uint8_t *buf, size_t len, uint32_t timeout_ms);
};

#endif /* AC79_CORE_WEBSOCKETCLIENT_H */
