#include "WebSocketClient.h"
#include "Arduino.h"
#include "WiFi.h"
#include "WiFiClientSecure.h"
#include "mbedtls/base64.h"
#include "mbedtls_port.h"

#include <cstdlib>
#include <cstring>

static bool parse_ws_url(const char *url, bool *is_wss, String *host, uint16_t *port, String *path)
{
    if (url == nullptr) {
        return false;
    }
    const char *p = nullptr;
    uint16_t def_port = 80U;
    if (std::strncmp(url, "wss://", 6) == 0) {
        *is_wss = true;
        p = url + 6;
        def_port = 443U;
    } else if (std::strncmp(url, "ws://", 5) == 0) {
        *is_wss = false;
        p = url + 5;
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

WebSocketClient::~WebSocketClient()
{
    close(1000U);
}

void WebSocketClient::setHeader(const char *name, const char *value)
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

void WebSocketClient::clearHeaders(void)
{
    for (size_t i = 0U; i < MAX_HEADERS; i++) {
        headers_[i].name.clear();
        headers_[i].value.clear();
    }
    header_count_ = 0U;
}

void WebSocketClient::setInsecure(bool insecure)
{
    insecure_ = insecure;
}

void WebSocketClient::setCACert(const char *rootCA)
{
    ca_cert_ = rootCA;
    if (rootCA != nullptr) {
        insecure_ = false;
    }
}

void WebSocketClient::setTimeout(uint32_t timeout_ms)
{
    timeout_ms_ = timeout_ms;
    if (tls_ != nullptr) {
        tls_->setSocketTimeout(timeout_ms_);
    } else if (tcp_ != nullptr) {
        tcp_->setSocketTimeout(timeout_ms_);
    }
}

bool WebSocketClient::connect(const char *url)
{
    close(1000U);

    bool is_wss = false;
    String host;
    uint16_t port = 80U;
    String path;
    if (!parse_ws_url(url, &is_wss, &host, &port, &path)) {
        return false;
    }

    if (is_wss) {
        tls_ = new WiFiClientSecure();
        if (tls_ == nullptr) {
            return false;
        }
        if (ca_cert_ != nullptr) {
            tls_->setCACert(ca_cert_);
        } else if (insecure_) {
            tls_->setInsecure();
        }
        tls_->setSocketTimeout(timeout_ms_);
        if (!tls_->connect(host.c_str(), port, timeout_ms_)) {
            delete tls_;
            tls_ = nullptr;
            return false;
        }
        client_ = tls_;
    } else {
        tcp_ = new WiFiClient();
        if (tcp_ == nullptr) {
            return false;
        }
        if (!tcp_->connect(host.c_str(), port, timeout_ms_)) {
            delete tcp_;
            tcp_ = nullptr;
            return false;
        }
        client_ = tcp_;
    }

    uint8_t nonce[16];
    ac79_random_bytes(nonce, sizeof(nonce));
    unsigned char key_b64[32] = {0};
    size_t key_len = 0U;
    if (mbedtls_base64_encode(key_b64, sizeof(key_b64), &key_len, nonce, sizeof(nonce)) != 0) {
        close(1000U);
        return false;
    }

    String req;
    req.reserve(512U);
    req += "GET ";
    req += path;
    req += " HTTP/1.1\r\nHost: ";
    req += host;
    uint16_t def_port = is_wss ? 443U : 80U;
    if (port != def_port) {
        req += ":";
        req += (unsigned long)port;
    }
    req += "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
           "Sec-WebSocket-Key: ";
    req += reinterpret_cast<const char *>(key_b64);
    req += "\r\n";

    for (size_t i = 0U; i < header_count_; i++) {
        req += headers_[i].name;
        req += ": ";
        req += headers_[i].value;
        req += "\r\n";
    }
    req += "\r\n";

    if (client_->write(reinterpret_cast<const uint8_t *>(req.c_str()), req.length()) != req.length()) {
        close(1000U);
        return false;
    }

    /* Read HTTP Upgrade response byte-by-byte until \r\n\r\n so no frame byte is lost. */
    char hdr[1024];
    size_t hdr_len = 0U;
    bool hdr_done = false;
    while (hdr_len + 1U < sizeof(hdr)) {
        int c = client_->read();
        if (c < 0) {
            break;
        }
        hdr[hdr_len++] = (char)c;
        if (hdr_len >= 4U &&
            hdr[hdr_len - 4U] == '\r' && hdr[hdr_len - 3U] == '\n' &&
            hdr[hdr_len - 2U] == '\r' && hdr[hdr_len - 1U] == '\n') {
            hdr_done = true;
            break;
        }
    }
    hdr[hdr_len] = '\0';

    if (!hdr_done || std::strstr(hdr, " 101 ") == nullptr) {
        close(1000U);
        return false;
    }

    connected_ = true;
    return true;
}

bool WebSocketClient::isConnected(void)
{
    if (!connected_ || client_ == nullptr) {
        return false;
    }
    if (!client_->connected()) {
        connected_ = false;
        return false;
    }
    return true;
}

void WebSocketClient::close(uint16_t code)
{
    if (connected_ && client_ != nullptr && client_->connected()) {
        uint8_t payload[2] = { (uint8_t)(code >> 8), (uint8_t)(code & 0xffU) };
        (void)sendFrame(WS_OP_CLOSE, payload, sizeof(payload));
    }
    connected_ = false;
    client_ = nullptr;
    if (tls_ != nullptr) {
        tls_->stop();
        delete tls_;
        tls_ = nullptr;
    }
    if (tcp_ != nullptr) {
        tcp_->stop();
        delete tcp_;
        tcp_ = nullptr;
    }
}

bool WebSocketClient::sendFrame(uint8_t opcode, const uint8_t *data, size_t len)
{
    if (!isConnected() || client_ == nullptr) {
        return false;
    }

    uint8_t hdr[14];
    size_t hlen = 0U;
    hdr[hlen++] = (uint8_t)(0x80U | (opcode & 0x0fU));

    if (len < 126U) {
        hdr[hlen++] = (uint8_t)(0x80U | len);
    } else if (len <= 0xffffU) {
        hdr[hlen++] = 0x80U | 126U;
        hdr[hlen++] = (uint8_t)((len >> 8) & 0xffU);
        hdr[hlen++] = (uint8_t)(len & 0xffU);
    } else {
        hdr[hlen++] = 0x80U | 127U;
        for (int i = 7; i >= 0; i--) {
            hdr[hlen++] = (i >= 4) ? 0U : (uint8_t)((len >> (i * 8)) & 0xffU);
        }
    }

    uint8_t mask[4];
    ac79_random_bytes(mask, sizeof(mask));
    std::memcpy(hdr + hlen, mask, sizeof(mask));
    hlen += 4U;

    if (len == 0U || data == nullptr) {
        if (client_->write(hdr, hlen) != hlen) {
            connected_ = false;
            return false;
        }
        return true;
    }

    if (len <= 512U) {
        uint8_t frame[528];
        std::memcpy(frame, hdr, hlen);
        for (size_t i = 0U; i < len; i++) {
            frame[hlen + i] = (uint8_t)(data[i] ^ mask[i & 3U]);
        }
        size_t total = hlen + len;
        if (client_->write(frame, total) != total) {
            connected_ = false;
            return false;
        }
        return true;
    }

    if (client_->write(hdr, hlen) != hlen) {
        connected_ = false;
        return false;
    }

    uint8_t *masked = static_cast<uint8_t *>(std::malloc(len));
    if (masked == nullptr) {
        return false;
    }
    for (size_t i = 0U; i < len; i++) {
        masked[i] = (uint8_t)(data[i] ^ mask[i & 3U]);
    }
    size_t sent = client_->write(masked, len);
    std::free(masked);
    if (sent != len) {
        connected_ = false;
        return false;
    }
    return true;
}

bool WebSocketClient::sendText(const char *text, size_t len)
{
    return sendFrame(WS_OP_TEXT, reinterpret_cast<const uint8_t *>(text), len);
}

bool WebSocketClient::sendText(const String &text)
{
    return sendText(text.c_str(), text.length());
}

bool WebSocketClient::sendBinary(const uint8_t *data, size_t len)
{
    return sendFrame(WS_OP_BINARY, data, len);
}

bool WebSocketClient::sendPing(const uint8_t *data, size_t len)
{
    return sendFrame(WS_OP_PING, data, (len > 125U) ? 125U : len);
}

bool WebSocketClient::readExact(uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if (client_ == nullptr) {
        return false;
    }
    uint32_t start = millis();
    size_t got = 0U;
    while (got < len) {
        int n = client_->read(buf + got, len - got);
        if (n > 0) {
            got += (size_t)n;
            continue;
        }
        if (!isConnected()) {
            return false;
        }
        if ((uint32_t)(millis() - start) >= timeout_ms) {
            return false;
        }
        delay(2);
    }
    return true;
}

int WebSocketClient::readMessage(uint8_t *opcode_out, uint8_t *buf, size_t buf_cap,
                                 size_t *out_len, uint32_t timeout_ms)
{
    if (out_len != nullptr) {
        *out_len = 0U;
    }
    if (!isConnected() || client_ == nullptr) {
        return -1;
    }

    uint32_t start_ms = millis();
    uint32_t frag_start_ms = 0U;
    size_t total_msg = 0U;
    uint8_t msg_opcode = WS_OP_TEXT;
    bool in_fragment = false;

    for (;;) {
        int avail = client_->available();
        if (avail <= 0) {
            if (!client_->connected()) {
                connected_ = false;
                return -1;
            }
            if (in_fragment) {
                if ((uint32_t)(millis() - frag_start_ms) >= 4000U) {
                    connected_ = false;
                    return -1;
                }
            } else {
                if (timeout_ms == 0U || (uint32_t)(millis() - start_ms) >= timeout_ms) {
                    return 0;
                }
            }
            delay(2);
            continue;
        }

        uint8_t hdr2[2];
        if (!readExact(hdr2, 2U, 2000U)) {
            connected_ = false;
            return -1;
        }
        bool fin = (hdr2[0] & 0x80U) != 0U;
        uint8_t op = hdr2[0] & 0x0fU;
        bool masked = (hdr2[1] & 0x80U) != 0U;
        uint64_t plen = hdr2[1] & 0x7fU;

        if (plen == 126U) {
            uint8_t ext[2];
            if (!readExact(ext, 2U, 2000U)) {
                connected_ = false;
                return -1;
            }
            plen = ((uint64_t)ext[0] << 8) | ext[1];
        } else if (plen == 127U) {
            uint8_t ext[8];
            if (!readExact(ext, 8U, 2000U)) {
                connected_ = false;
                return -1;
            }
            plen = 0U;
            for (int i = 0; i < 8; i++) {
                plen = (plen << 8) | ext[i];
            }
        }

        uint8_t rmask[4] = {0};
        if (masked) {
            if (!readExact(rmask, 4U, 2000U)) {
                connected_ = false;
                return -1;
            }
        }

        if (op == WS_OP_PING || op == WS_OP_PONG || op == WS_OP_CLOSE) {
            uint8_t ctrl[128];
            size_t clen = (plen < sizeof(ctrl)) ? (size_t)plen : sizeof(ctrl);
            if (clen > 0U) {
                if (!readExact(ctrl, clen, 2000U)) {
                    connected_ = false;
                    return -1;
                }
                if (masked) {
                    for (size_t i = 0U; i < clen; i++) ctrl[i] ^= rmask[i & 3U];
                }
            }
            /* Drain any overflow bytes on malformed control frame. */
            uint64_t extra = (plen > clen) ? (plen - clen) : 0U;
            uint8_t sink[32];
            while (extra > 0U) {
                size_t d = (extra > sizeof(sink)) ? sizeof(sink) : (size_t)extra;
                if (!readExact(sink, d, 2000U)) {
                    connected_ = false;
                    return -1;
                }
                extra -= d;
            }

            if (op == WS_OP_PING) {
                (void)sendFrame(WS_OP_PONG, ctrl, clen);
            } else if (op == WS_OP_CLOSE) {
                connected_ = false;
                return -1;
            }
            continue;
        }

        if (!in_fragment && op != WS_OP_CONT) {
            msg_opcode = op;
            in_fragment = true;
            frag_start_ms = millis();
        }

        size_t take = 0U;
        if (buf != nullptr && buf_cap > total_msg) {
            size_t room = buf_cap - total_msg;
            take = (plen < room) ? (size_t)plen : room;
        }
        if (take > 0U) {
            if (!readExact(buf + total_msg, take, 4000U)) {
                connected_ = false;
                return -1;
            }
            if (masked) {
                for (size_t i = 0U; i < take; i++) {
                    buf[total_msg + i] ^= rmask[i & 3U];
                }
            }
            total_msg += take;
        }

        uint64_t rem = plen - take;
        uint8_t sink[128];
        size_t mask_off = take;
        while (rem > 0U) {
            size_t d = (rem > sizeof(sink)) ? sizeof(sink) : (size_t)rem;
            if (!readExact(sink, d, 4000U)) {
                connected_ = false;
                return -1;
            }
            mask_off += d;
            rem -= d;
        }
        (void)mask_off;

        if (fin) {
            if (opcode_out != nullptr) *opcode_out = msg_opcode;
            if (out_len != nullptr) *out_len = total_msg;
            return 1;
        }
    }
}
