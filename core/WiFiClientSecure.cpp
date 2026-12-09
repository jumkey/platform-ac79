#include "WiFiClientSecure.h"
#include "Arduino.h"
#include "WiFi.h"
#include "lwip/sockets.h"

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

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

#include <cstring>

struct TlsBioCtx {
    int *fd_ptr = nullptr;
    bool nonblocking_probe = false;
};

struct WiFiClientSecure::TlsState {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt cacert;
    TlsBioCtx bio;
};

static int tls_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
    int fd = *static_cast<TlsBioCtx *>(ctx)->fd_ptr;
    if (fd < 0) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    int ret = lwip_send(fd, buf, len, 0);
    if (ret < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return ret;
}

static int tls_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
    TlsBioCtx *st = static_cast<TlsBioCtx *>(ctx);
    int fd = *st->fd_ptr;
    if (fd < 0) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    int flags = st->nonblocking_probe ? MSG_DONTWAIT : 0;
    int ret = lwip_recv(fd, buf, len, flags);
    if (ret == 0) {
        return 0;
    }
    if (ret < 0) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return ret;
}

static int tls_bio_recv_timeout(void *ctx, unsigned char *buf, size_t len, uint32_t timeout)
{
    TlsBioCtx *st = static_cast<TlsBioCtx *>(ctx);
    int fd = *st->fd_ptr;
    if (fd < 0) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    if (st->nonblocking_probe) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(fd, &readfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 0;
        int sel = lwip_select(fd + 1, &readfds, nullptr, nullptr, &tv);
        if (sel == 0) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        if (sel < 0) {
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
        return tls_bio_recv(ctx, buf, len);
    }
    if (timeout > 0U) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(fd, &readfds);
        struct timeval tv;
        tv.tv_sec = (long)(timeout / 1000U);
        tv.tv_usec = (long)((timeout % 1000U) * 1000U);
        int sel = lwip_select(fd + 1, &readfds, nullptr, nullptr, &tv);
        if (sel == 0) {
            return MBEDTLS_ERR_SSL_TIMEOUT;
        }
        if (sel < 0) {
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
    }
    return tls_bio_recv(ctx, buf, len);
}

WiFiClientSecure::~WiFiClientSecure()
{
    stop();
}

void WiFiClientSecure::setCACert(const char *rootCA)
{
    ca_cert_ = rootCA;
    if (rootCA != nullptr) {
        insecure_ = false;
    }
}

void WiFiClientSecure::setInsecure(void)
{
    insecure_ = true;
}

void WiFiClientSecure::setTimeout(uint32_t seconds)
{
    setSocketTimeout(seconds * 1000U);
}

void WiFiClientSecure::setSocketTimeout(uint32_t timeout_ms)
{
    socket_timeout_ms_ = timeout_ms;
    if (fd_ >= 0) {
        struct timeval tv;
        tv.tv_sec = (long)(socket_timeout_ms_ / 1000U);
        tv.tv_usec = (long)((socket_timeout_ms_ % 1000U) * 1000U);
        lwip_setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        lwip_setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    if (tls_ != nullptr) {
        mbedtls_ssl_conf_read_timeout(&tls_->conf, socket_timeout_ms_);
    }
}

void WiFiClientSecure::setHandshakeTimeout(uint32_t timeout_ms)
{
    handshake_timeout_ms_ = timeout_ms;
}

int WiFiClientSecure::lastError(char *buf, size_t size) const
{
    if (buf != nullptr && size > 0U) {
        buf[0] = '\0';
        if (last_err_ != 0) {
            mbedtls_strerror(last_err_, buf, size);
        }
    }
    return last_err_;
}

bool WiFiClientSecure::startTlsHandshake(const char *sni_host)
{
    tls_ = new TlsState();
    if (tls_ == nullptr) {
        last_err_ = MBEDTLS_ERR_SSL_ALLOC_FAILED;
        return false;
    }

    mbedtls_ssl_init(&tls_->ssl);
    mbedtls_ssl_config_init(&tls_->conf);
    mbedtls_entropy_init(&tls_->entropy);
    mbedtls_ctr_drbg_init(&tls_->ctr_drbg);
    mbedtls_x509_crt_init(&tls_->cacert);
    tls_->bio.fd_ptr = &fd_;
    tls_->bio.nonblocking_probe = false;

    static const char pers[] = "ac79_tls";
    int ret = mbedtls_ctr_drbg_seed(&tls_->ctr_drbg, mbedtls_entropy_func, &tls_->entropy,
                                    reinterpret_cast<const unsigned char *>(pers), sizeof(pers) - 1U);
    if (ret != 0) {
        last_err_ = ret;
        return false;
    }

    ret = mbedtls_ssl_config_defaults(&tls_->conf,
                                      MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        last_err_ = ret;
        return false;
    }

    if (insecure_) {
        mbedtls_ssl_conf_authmode(&tls_->conf, MBEDTLS_SSL_VERIFY_NONE);
    } else if (ca_cert_ != nullptr) {
        ret = mbedtls_x509_crt_parse(&tls_->cacert,
                                     reinterpret_cast<const unsigned char *>(ca_cert_),
                                     std::strlen(ca_cert_) + 1U);
        if (ret < 0) {
            last_err_ = ret;
            return false;
        }
        mbedtls_ssl_conf_ca_chain(&tls_->conf, &tls_->cacert, nullptr);
        mbedtls_ssl_conf_authmode(&tls_->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else {
        /* Fail closed when neither CA cert nor setInsecure() was provided. */
        mbedtls_ssl_conf_authmode(&tls_->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    }

    mbedtls_ssl_conf_rng(&tls_->conf, mbedtls_ctr_drbg_random, &tls_->ctr_drbg);
    mbedtls_ssl_conf_read_timeout(&tls_->conf, handshake_timeout_ms_);

    ret = mbedtls_ssl_setup(&tls_->ssl, &tls_->conf);
    if (ret != 0) {
        last_err_ = ret;
        return false;
    }

    if (sni_host != nullptr && sni_host[0] != '\0') {
        ret = mbedtls_ssl_set_hostname(&tls_->ssl, sni_host);
        if (ret != 0) {
            last_err_ = ret;
            return false;
        }
    }

    mbedtls_ssl_set_bio(&tls_->ssl, &tls_->bio, tls_bio_send, tls_bio_recv, tls_bio_recv_timeout);

    while ((ret = mbedtls_ssl_handshake(&tls_->ssl)) != 0) {
        if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
            last_err_ = ret;
            return false;
        }
    }

    mbedtls_ssl_conf_read_timeout(&tls_->conf, socket_timeout_ms_);
    last_err_ = 0;
    return true;
}

int WiFiClientSecure::connect(IPAddress ip, uint16_t port)
{
    stop();
    int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return 0;
    }
    fd_ = fd;
    setSocketTimeout(socket_timeout_ms_);

    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = lwip_htons(port);
    sa.sin_addr.s_addr = (uint32_t)ip;

    if (lwip_connect(fd_, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        stop();
        return 0;
    }
    if (!startTlsHandshake(nullptr)) {
        stop();
        return 0;
    }
    rx_eof_ = false;
    peek_char_ = -1;
    return 1;
}

int WiFiClientSecure::connect(const char *host, uint16_t port)
{
    return connect(host, port, socket_timeout_ms_) ? 1 : 0;
}

bool WiFiClientSecure::connect(const char *host, uint16_t port, uint32_t timeout_ms)
{
    stop();
    socket_timeout_ms_ = timeout_ms;
    uint32_t ipv4 = 0U;
    if (!WiFi.hostByName(host, &ipv4)) {
        return false;
    }

    int fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    fd_ = fd;
    setSocketTimeout(socket_timeout_ms_);

    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = lwip_htons(port);
    sa.sin_addr.s_addr = ipv4;

    if (lwip_connect(fd_, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        stop();
        return false;
    }
    if (!startTlsHandshake(host)) {
        stop();
        return false;
    }
    rx_eof_ = false;
    peek_char_ = -1;
    return true;
}

size_t WiFiClientSecure::write(uint8_t b)
{
    return write(&b, 1U);
}

size_t WiFiClientSecure::write(const uint8_t *buf, size_t size)
{
    return write(static_cast<const void *>(buf), size);
}

size_t WiFiClientSecure::write(const void *buf, size_t len)
{
    if (tls_ == nullptr || fd_ < 0 || buf == nullptr || len == 0U) {
        return 0U;
    }
    const unsigned char *p = static_cast<const unsigned char *>(buf);
    size_t sent = 0U;
    uint32_t start_ms = millis();
    while (sent < len) {
        int ret = mbedtls_ssl_write(&tls_->ssl, p + sent, len - sent);
        if (ret > 0) {
            sent += (size_t)ret;
            start_ms = millis();
        } else if (ret == MBEDTLS_ERR_SSL_WANT_WRITE || ret == MBEDTLS_ERR_SSL_WANT_READ) {
            if ((uint32_t)(millis() - start_ms) >= socket_timeout_ms_) {
                last_err_ = MBEDTLS_ERR_SSL_TIMEOUT;
                rx_eof_ = true;
                break;
            }
            delay(1);
            continue;
        } else {
            last_err_ = ret;
            rx_eof_ = true;
            break;
        }
    }
    return sent;
}

int WiFiClientSecure::available(void)
{
    int avail = (peek_char_ >= 0) ? 1 : 0;
    if (tls_ == nullptr || fd_ < 0) {
        return avail;
    }
    size_t ssl_avail = mbedtls_ssl_get_bytes_avail(&tls_->ssl);
    if (ssl_avail > 0U || rx_eof_) {
        return avail + (int)ssl_avail;
    }

    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(fd_, &readfds);
    struct timeval zero_tv;
    zero_tv.tv_sec = 0;
    zero_tv.tv_usec = 0;
    int sel = lwip_select(fd_ + 1, &readfds, nullptr, nullptr, &zero_tv);
    if (sel < 0) {
        rx_eof_ = true;
        return avail;
    }
    if (sel > 0 && peek_char_ < 0) {
        uint8_t b = 0U;
        tls_->bio.nonblocking_probe = true;
        int n = mbedtls_ssl_read(&tls_->ssl, &b, 1U);
        tls_->bio.nonblocking_probe = false;
        if (n == 1) {
            peek_char_ = (int)b;
            avail = 1;
        } else if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            /* Partial TLS record still arriving; keep rx_eof_ = false. */
        } else {
            if (n < 0) {
                last_err_ = n;
            }
            rx_eof_ = true;
        }
    }
    ssl_avail = mbedtls_ssl_get_bytes_avail(&tls_->ssl);
    return avail + (int)ssl_avail;
}

int WiFiClientSecure::peek(void)
{
    if (peek_char_ >= 0) {
        return peek_char_;
    }
    uint8_t b = 0U;
    if (read(&b, 1U) == 1) {
        peek_char_ = (int)b;
        return peek_char_;
    }
    return -1;
}

int WiFiClientSecure::read(uint8_t *buf, size_t size)
{
    if (buf == nullptr || size == 0U) {
        return 0;
    }
    size_t got = 0U;
    if (peek_char_ >= 0) {
        buf[got++] = (uint8_t)peek_char_;
        peek_char_ = -1;
        if (got >= size || tls_ == nullptr || mbedtls_ssl_get_bytes_avail(&tls_->ssl) == 0U) {
            return (int)got;
        }
    }
    if (got < size && tls_ != nullptr && fd_ >= 0 && !rx_eof_) {
        uint32_t start_ms = millis();
        for (;;) {
            int ret = mbedtls_ssl_read(&tls_->ssl, buf + got, size - got);
            if (ret > 0) {
                got += (size_t)ret;
                break;
            }
            if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
                if (got > 0U) {
                    break;
                }
                if ((uint32_t)(millis() - start_ms) >= socket_timeout_ms_) {
                    break;
                }
                delay(1);
                continue;
            }
            if (ret == MBEDTLS_ERR_SSL_TIMEOUT) {
                last_err_ = ret;
                break;
            }
            if (ret < 0) {
                last_err_ = ret;
            }
            rx_eof_ = true;
            break;
        }
    }
    return (got > 0U) ? (int)got : -1;
}

int WiFiClientSecure::read(void)
{
    uint8_t b = 0U;
    return (read(&b, 1U) == 1) ? (int)b : -1;
}

void WiFiClientSecure::flush(void)
{
}

void WiFiClientSecure::stop(void)
{
    if (tls_ != nullptr) {
        if (fd_ >= 0) {
            (void)mbedtls_ssl_close_notify(&tls_->ssl);
        }
        mbedtls_x509_crt_free(&tls_->cacert);
        mbedtls_ctr_drbg_free(&tls_->ctr_drbg);
        mbedtls_entropy_free(&tls_->entropy);
        mbedtls_ssl_config_free(&tls_->conf);
        mbedtls_ssl_free(&tls_->ssl);
        delete tls_;
        tls_ = nullptr;
    }
    if (fd_ >= 0) {
        lwip_close(fd_);
        fd_ = -1;
    }
    peek_char_ = -1;
    rx_eof_ = true;
}

uint8_t WiFiClientSecure::connected(void)
{
    if (fd_ < 0 || tls_ == nullptr) {
        return 0U;
    }
    if (!rx_eof_ && peek_char_ < 0 && mbedtls_ssl_get_bytes_avail(&tls_->ssl) == 0U) {
        (void)available();
    }
    if (rx_eof_ && peek_char_ < 0 && mbedtls_ssl_get_bytes_avail(&tls_->ssl) == 0U) {
        return 0U;
    }
    return 1U;
}

WiFiClientSecure::operator bool()
{
    return (fd_ >= 0 && tls_ != nullptr);
}
