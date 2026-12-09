#ifndef AC79_CORE_HTTPCLIENT_H
#define AC79_CORE_HTTPCLIENT_H

#include "WString.h"
#include <stddef.h>
#include <stdint.h>

/**
 * Arduino-style HTTP/HTTPS client supporting GET, POST, custom headers,
 * Content-Length, and Transfer-Encoding: chunked over WiFiClient / WiFiClientSecure.
 */
class HTTPClient {
public:
    HTTPClient() = default;
    ~HTTPClient();

    bool begin(const char *url);
    bool begin(const String &url);
    void end(void);

    void setInsecure(bool insecure = true);
    void setCACert(const char *rootCA);
    void setTimeout(uint32_t timeout_ms);
    void addHeader(const char *name, const char *value);
    void clearHeaders(void);

    int GET(void);
    int POST(const uint8_t *payload, size_t len);
    int POST(const String &payload);
    int POST(const char *payload);

    String getString(void);
    int getSize(void) const { return resp_len_; }

    /* Backward-compatible one-shot helpers supporting http:// and https://. */
    static int get(const char *url, char *body_buf, size_t body_cap,
                   size_t *out_len = nullptr, uint32_t timeout_ms = 8000U);
    static int getString(const char *url, String &out_body, uint32_t timeout_ms = 8000U);

private:
    enum { MAX_HEADERS = 12 };
    struct HeaderEntry {
        String name;
        String value;
    };

    bool is_https_ = false;
    bool insecure_ = false;
    const char *ca_cert_ = nullptr;
    uint32_t timeout_ms_ = 8000U;
    String host_;
    uint16_t port_ = 80U;
    String path_;
    HeaderEntry headers_[MAX_HEADERS];
    size_t header_count_ = 0U;
    String response_;
    int resp_len_ = -1;

    int sendRequest(const char *method, const uint8_t *payload, size_t len);
};

#endif /* AC79_CORE_HTTPCLIENT_H */
