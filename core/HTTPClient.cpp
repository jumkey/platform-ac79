#include "HTTPClient.h"
#include "Arduino.h"
#include "WiFi.h"
#include "WiFiClientSecure.h"

#include <cctype>
#include <cstdlib>
#include <cstring>

static bool parse_url(const char *url, bool *is_https, String *host, uint16_t *port, String *path)
{
    if (url == nullptr) {
        return false;
    }
    const char *p = nullptr;
    uint16_t def_port = 80U;
    if (std::strncmp(url, "https://", 8) == 0) {
        *is_https = true;
        p = url + 8;
        def_port = 443U;
    } else if (std::strncmp(url, "http://", 7) == 0) {
        *is_https = false;
        p = url + 7;
        def_port = 80U;
    } else {
        return false;
    }

    const char *slash = std::strchr(p, '/');
    const char *host_end = (slash != nullptr) ? slash : (p + std::strlen(p));
    const char *colon = std::strchr(p, ':');

    uint16_t parsed_port = def_port;
    size_t host_len = (size_t)(host_end - p);
    if (colon != nullptr && colon < host_end) {
        host_len = (size_t)(colon - p);
        uint32_t acc = 0U;
        for (const char *c = colon + 1; c < host_end; c++) {
            if (*c < '0' || *c > '9') {
                return false;
            }
            acc = acc * 10U + (uint32_t)(*c - '0');
        }
        if (acc == 0U || acc > 65535U) {
            return false;
        }
        parsed_port = (uint16_t)acc;
    }
    if (host_len == 0U) {
        return false;
    }

    *host = "";
    host->concat(p, (unsigned int)host_len);
    *port = parsed_port;
    *path = (slash != nullptr) ? String(slash) : String("/");
    return true;
}

static bool ci_equals(const char *a, size_t n, const char *lit)
{
    size_t ln = std::strlen(lit);
    if (n != ln) {
        return false;
    }
    for (size_t i = 0U; i < n; i++) {
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)lit[i])) {
            return false;
        }
    }
    return true;
}

static bool ci_contains(const char *hay, size_t hay_len, const char *needle)
{
    size_t nlen = std::strlen(needle);
    if (nlen == 0U || hay_len < nlen) {
        return false;
    }
    for (size_t i = 0U; i <= hay_len - nlen; i++) {
        if (ci_equals(hay + i, nlen, needle)) {
            return true;
        }
    }
    return false;
}

static int parse_status_line(const char *line)
{
    if (std::strncmp(line, "HTTP/", 5) != 0) {
        return -4;
    }
    const char *sp = std::strchr(line, ' ');
    if (sp == nullptr) {
        return -4;
    }
    while (*sp == ' ') {
        sp++;
    }
    int code = 0;
    for (int i = 0; i < 3; i++) {
        if (sp[i] < '0' || sp[i] > '9') {
            return -4;
        }
        code = code * 10 + (sp[i] - '0');
    }
    return code;
}

static bool read_line_cr_lf(Client *client, char *out, size_t cap, size_t *len_out)
{
    size_t pos = 0U;
    while (pos + 1U < cap) {
        int c = client->read();
        if (c < 0) {
            out[pos] = '\0';
            if (len_out) *len_out = pos;
            return pos > 0U;
        }
        if (c == '\n') {
            if (pos > 0U && out[pos - 1U] == '\r') {
                pos--;
            }
            out[pos] = '\0';
            if (len_out) *len_out = pos;
            return true;
        }
        out[pos++] = (char)c;
    }
    out[pos] = '\0';
    if (len_out) *len_out = pos;
    return true;
}

HTTPClient::~HTTPClient()
{
    end();
}

bool HTTPClient::begin(const char *url)
{
    end();
    return parse_url(url, &is_https_, &host_, &port_, &path_);
}

bool HTTPClient::begin(const String &url)
{
    return begin(url.c_str());
}

void HTTPClient::end(void)
{
    response_.clear();
    resp_len_ = -1;
}

void HTTPClient::setInsecure(bool insecure)
{
    insecure_ = insecure;
}

void HTTPClient::setCACert(const char *rootCA)
{
    ca_cert_ = rootCA;
    if (rootCA != nullptr) {
        insecure_ = false;
    }
}

void HTTPClient::setTimeout(uint32_t timeout_ms)
{
    timeout_ms_ = timeout_ms;
}

void HTTPClient::addHeader(const char *name, const char *value)
{
    if (name == nullptr || value == nullptr) {
        return;
    }
    for (size_t i = 0U; i < header_count_; i++) {
        if (headers_[i].name.equalsIgnoreCase(name)) {
            headers_[i].value = value;
            return;
        }
    }
    if (header_count_ < MAX_HEADERS) {
        headers_[header_count_].name = name;
        headers_[header_count_].value = value;
        header_count_++;
    }
}

void HTTPClient::clearHeaders(void)
{
    for (size_t i = 0U; i < MAX_HEADERS; i++) {
        headers_[i].name.clear();
        headers_[i].value.clear();
    }
    header_count_ = 0U;
}

int HTTPClient::GET(void)
{
    return sendRequest("GET", nullptr, 0U);
}

int HTTPClient::POST(const uint8_t *payload, size_t len)
{
    return sendRequest("POST", payload, len);
}

int HTTPClient::POST(const String &payload)
{
    return sendRequest("POST", reinterpret_cast<const uint8_t *>(payload.c_str()), payload.length());
}

int HTTPClient::POST(const char *payload)
{
    if (payload == nullptr) {
        return sendRequest("POST", nullptr, 0U);
    }
    return sendRequest("POST", reinterpret_cast<const uint8_t *>(payload), std::strlen(payload));
}

String HTTPClient::getString(void)
{
    return response_;
}

int HTTPClient::sendRequest(const char *method, const uint8_t *payload, size_t len)
{
    response_.clear();
    resp_len_ = -1;
    if (host_.isEmpty()) {
        return -1;
    }

    WiFiClient tcp_client;
    WiFiClientSecure tls_client;
    Client *client = nullptr;

    if (is_https_) {
        if (ca_cert_ != nullptr) {
            tls_client.setCACert(ca_cert_);
        } else if (insecure_) {
            tls_client.setInsecure();
        }
        tls_client.setSocketTimeout(timeout_ms_);
        if (!tls_client.connect(host_.c_str(), port_, timeout_ms_)) {
            return -2;
        }
        client = &tls_client;
    } else {
        if (!tcp_client.connect(host_.c_str(), port_, timeout_ms_)) {
            return -2;
        }
        client = &tcp_client;
    }

    String req;
    req.reserve(512U);
    req += method;
    req += " ";
    req += path_;
    req += " HTTP/1.1\r\nHost: ";
    req += host_;
    uint16_t def_port = is_https_ ? 443U : 80U;
    if (port_ != def_port) {
        req += ":";
        req += (unsigned long)port_;
    }
    req += "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";

    bool has_ua = false;
    bool has_cl = false;
    for (size_t i = 0U; i < header_count_; i++) {
        if (headers_[i].name.equalsIgnoreCase("User-Agent")) has_ua = true;
        if (headers_[i].name.equalsIgnoreCase("Content-Length")) has_cl = true;
        req += headers_[i].name;
        req += ": ";
        req += headers_[i].value;
        req += "\r\n";
    }
    if (!has_ua) {
        req += "User-Agent: AC79-Arduino/0.1\r\n";
    }
    if (!has_cl && (len > 0U || std::strcmp(method, "POST") == 0)) {
        req += "Content-Length: ";
        req += (unsigned long)len;
        req += "\r\n";
    }
    req += "\r\n";

    if (client->write(reinterpret_cast<const uint8_t *>(req.c_str()), req.length()) != req.length()) {
        client->stop();
        return -3;
    }
    if (len > 0U && payload != nullptr) {
        if (client->write(payload, len) != len) {
            client->stop();
            return -3;
        }
    }

    char line[512];
    size_t line_len = 0U;
    if (!read_line_cr_lf(client, line, sizeof(line), &line_len)) {
        client->stop();
        return -4;
    }
    int status = parse_status_line(line);
    if (status < 0) {
        client->stop();
        return -4;
    }

    bool chunked = false;
    int32_t content_length = -1;
    while (read_line_cr_lf(client, line, sizeof(line), &line_len)) {
        if (line_len == 0U) {
            break;
        }
        const char *colon = std::strchr(line, ':');
        if (colon == nullptr) {
            continue;
        }
        size_t klen = (size_t)(colon - line);
        const char *val = colon + 1;
        while (*val == ' ' || *val == '\t') {
            val++;
        }
        if (ci_equals(line, klen, "Transfer-Encoding") &&
            ci_contains(val, std::strlen(val), "chunked")) {
            chunked = true;
        } else if (ci_equals(line, klen, "Content-Length")) {
            content_length = (int32_t)std::strtol(val, nullptr, 10);
        }
    }

    uint8_t rx[256];
    if (chunked) {
        for (;;) {
            if (!read_line_cr_lf(client, line, sizeof(line), &line_len)) {
                break;
            }
            if (line_len == 0U) {
                continue;
            }
            unsigned long chunk_sz = std::strtoul(line, nullptr, 16);
            if (chunk_sz == 0UL) {
                /* Drain trailing CRLF after last-chunk. */
                (void)read_line_cr_lf(client, line, sizeof(line), &line_len);
                break;
            }
            unsigned long rem = chunk_sz;
            while (rem > 0UL) {
                size_t want = (rem > sizeof(rx)) ? sizeof(rx) : (size_t)rem;
                int n = client->read(rx, want);
                if (n <= 0) {
                    rem = 0UL;
                    break;
                }
                if (response_.length() < 32768U) {
                    response_.concat(reinterpret_cast<const char *>(rx), (unsigned int)n);
                }
                rem -= (unsigned long)n;
            }
            /* Consume CRLF after chunk payload. */
            (void)client->read();
            (void)client->read();
        }
    } else if (content_length >= 0) {
        int32_t rem = content_length;
        if (content_length > 0 && content_length <= 32768) {
            response_.reserve((unsigned int)content_length);
        }
        while (rem > 0) {
            size_t want = ((size_t)rem > sizeof(rx)) ? sizeof(rx) : (size_t)rem;
            int n = client->read(rx, want);
            if (n <= 0) {
                break;
            }
            if (response_.length() < 32768U) {
                response_.concat(reinterpret_cast<const char *>(rx), (unsigned int)n);
            }
            rem -= n;
        }
    } else {
        while (response_.length() < 32768U) {
            int n = client->read(rx, sizeof(rx));
            if (n <= 0) {
                break;
            }
            response_.concat(reinterpret_cast<const char *>(rx), (unsigned int)n);
        }
    }

    resp_len_ = (int)response_.length();
    client->stop();
    return status;
}

int HTTPClient::get(const char *url, char *body_buf, size_t body_cap,
                    size_t *out_len, uint32_t timeout_ms)
{
    HTTPClient http;
    if (!http.begin(url)) {
        return -1;
    }
    http.setInsecure(true);
    http.setTimeout(timeout_ms);
    int code = http.GET();
    if (code > 0) {
        String s = http.getString();
        size_t copy_len = s.length();
        if (body_buf != nullptr && body_cap > 0U) {
            if (copy_len >= body_cap) {
                copy_len = body_cap - 1U;
            }
            if (copy_len > 0U) {
                std::memcpy(body_buf, s.c_str(), copy_len);
            }
            body_buf[copy_len] = '\0';
        }
        if (out_len != nullptr) {
            *out_len = copy_len;
        }
    } else if (out_len != nullptr) {
        *out_len = 0U;
    }
    http.end();
    return code;
}

int HTTPClient::getString(const char *url, String &out_body, uint32_t timeout_ms)
{
    HTTPClient http;
    if (!http.begin(url)) {
        out_body.clear();
        return -1;
    }
    http.setInsecure(true);
    http.setTimeout(timeout_ms);
    int code = http.GET();
    out_body = (code > 0) ? http.getString() : String("");
    http.end();
    return code;
}
