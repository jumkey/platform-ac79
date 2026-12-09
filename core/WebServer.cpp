#include "WebServer.h"
#include "Arduino.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static const char *status_phrase(int code)
{
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 302: return "Found";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 500: return "Internal Server Error";
    default:  return "OK";
    }
}

WebServer::WebServer(uint16_t port)
    : port_(port), server_(port)
{
}

WebServer::~WebServer()
{
    stop();
}

void WebServer::begin(void)
{
    server_.begin();
    running_ = true;
}

void WebServer::begin(uint16_t port)
{
    stop();
    port_ = port;
    server_.setPort(port);
    server_.begin();
    running_ = true;
}

void WebServer::stop(void)
{
    if (running_) {
        server_.stop();
        running_ = false;
    }
}

void WebServer::on(const char *uri, THandlerFunction handler)
{
    on(uri, HTTP_ANY, handler);
}

void WebServer::on(const char *uri, HTTPMethod method, THandlerFunction handler)
{
    if (uri == nullptr || handler == nullptr) {
        return;
    }
    for (size_t i = 0U; i < route_count_; i++) {
        if (routes_[i].uri == uri && routes_[i].method == method) {
            routes_[i].fn = handler;
            routes_[i].fn_arg = nullptr;
            routes_[i].arg = nullptr;
            return;
        }
    }
    if (route_count_ >= MAX_ROUTES) {
        return;
    }
    routes_[route_count_].uri = uri;
    routes_[route_count_].method = method;
    routes_[route_count_].fn = handler;
    routes_[route_count_].fn_arg = nullptr;
    routes_[route_count_].arg = nullptr;
    route_count_++;
}

void WebServer::on(const char *uri, HTTPMethod method, THandlerArgFunction handler, void *arg)
{
    if (uri == nullptr || handler == nullptr) {
        return;
    }
    for (size_t i = 0U; i < route_count_; i++) {
        if (routes_[i].uri == uri && routes_[i].method == method) {
            routes_[i].fn = nullptr;
            routes_[i].fn_arg = handler;
            routes_[i].arg = arg;
            return;
        }
    }
    if (route_count_ >= MAX_ROUTES) {
        return;
    }
    routes_[route_count_].uri = uri;
    routes_[route_count_].method = method;
    routes_[route_count_].fn = nullptr;
    routes_[route_count_].fn_arg = handler;
    routes_[route_count_].arg = arg;
    route_count_++;
}

void WebServer::onNotFound(THandlerFunction handler)
{
    not_found_fn_ = handler;
    not_found_arg_fn_ = nullptr;
    not_found_arg_ = nullptr;
}

void WebServer::onNotFound(THandlerArgFunction handler, void *arg)
{
    not_found_fn_ = nullptr;
    not_found_arg_fn_ = handler;
    not_found_arg_ = arg;
}

String WebServer::urlDecode(const String &text)
{
    String out;
    out.reserve(text.length());
    const char *s = text.c_str();
    size_t len = text.length();
    for (size_t i = 0U; i < len; i++) {
        char c = s[i];
        if (c == '+') {
            out += ' ';
        } else if (c == '%' && i + 2U < len) {
            int hi = hex_nibble(s[i + 1U]);
            int lo = hex_nibble(s[i + 2U]);
            if (hi >= 0 && lo >= 0) {
                out += (char)((hi << 4) | lo);
                i += 2U;
            } else {
                out += c;
            }
        } else {
            out += c;
        }
    }
    return out;
}

void WebServer::clearRequestState(void)
{
    cur_uri_.clear();
    cur_method_ = HTTP_GET;
    for (size_t i = 0U; i < arg_count_; i++) {
        args_[i].key.clear();
        args_[i].value.clear();
    }
    arg_count_ = 0U;
    for (size_t i = 0U; i < resp_header_count_; i++) {
        resp_headers_[i].clear();
    }
    resp_header_count_ = 0U;
    response_sent_ = false;
}

void WebServer::parseQueryArgs(const String &query)
{
    const char *p = query.c_str();
    while (*p != '\0' && arg_count_ < MAX_ARGS) {
        const char *amp = std::strchr(p, '&');
        size_t pair_len = (amp != nullptr) ? (size_t)(amp - p) : std::strlen(p);
        if (pair_len > 0U) {
            String pair;
            pair.concat(p, (unsigned int)pair_len);
            int eq = pair.indexOf('=');
            if (eq >= 0) {
                args_[arg_count_].key = urlDecode(pair.substring(0U, (unsigned int)eq));
                args_[arg_count_].value = urlDecode(pair.substring((unsigned int)(eq + 1)));
            } else {
                args_[arg_count_].key = urlDecode(pair);
                args_[arg_count_].value = "";
            }
            arg_count_++;
        }
        if (amp == nullptr) {
            break;
        }
        p = amp + 1;
    }
}

void WebServer::sendHeader(const String &name, const String &value, bool first)
{
    (void)first;
    if (resp_header_count_ >= MAX_RESP_HEADERS) {
        return;
    }
    String line = name + ": " + value + "\r\n";
    resp_headers_[resp_header_count_++] = line;
}

void WebServer::send(int code, const char *content_type, const char *content)
{
    send(code, content_type, String((content != nullptr) ? content : ""));
}

void WebServer::send(int code, const char *content_type, const String &content)
{
    if (!cur_client_.connected()) {
        return;
    }
    char status_line[64];
    std::snprintf(status_line, sizeof(status_line), "HTTP/1.1 %d %s\r\n", code, status_phrase(code));

    String resp;
    resp.reserve(256U + content.length());
    resp += status_line;
    resp += "Content-Type: ";
    resp += (content_type != nullptr) ? content_type : "text/plain";
    resp += "\r\nContent-Length: ";
    resp += (unsigned long)content.length();
    resp += "\r\nConnection: close\r\n";
    for (size_t i = 0U; i < resp_header_count_; i++) {
        resp += resp_headers_[i];
    }
    resp += "\r\n";
    resp += content;

    cur_client_.write(reinterpret_cast<const uint8_t *>(resp.c_str()), resp.length());
    response_sent_ = true;
}

String WebServer::arg(const char *name) const
{
    if (name == nullptr) {
        return String();
    }
    for (size_t i = 0U; i < arg_count_; i++) {
        if (args_[i].key == name) {
            return args_[i].value;
        }
    }
    return String();
}

String WebServer::arg(int i) const
{
    if (i < 0 || (size_t)i >= arg_count_) {
        return String();
    }
    return args_[i].value;
}

String WebServer::argName(int i) const
{
    if (i < 0 || (size_t)i >= arg_count_) {
        return String();
    }
    return args_[i].key;
}

bool WebServer::hasArg(const char *name) const
{
    if (name == nullptr) {
        return false;
    }
    for (size_t i = 0U; i < arg_count_; i++) {
        if (args_[i].key == name) {
            return true;
        }
    }
    return false;
}

void WebServer::handleClient(void)
{
    if (!running_) {
        return;
    }

    WiFiClient client = server_.available();
    if (!client) {
        return;
    }

    cur_client_ = static_cast<WiFiClient &&>(client);
    cur_client_.setSocketTimeout(2000U);
    clearRequestState();

    /* Read HTTP request header block. */
    char req_buf[1536];
    size_t req_len = 0U;
    uint32_t start = millis();
    char *hdr_end = nullptr;
    while (req_len + 1U < sizeof(req_buf) && (uint32_t)(millis() - start) < 2000U) {
        int c = cur_client_.read();
        if (c < 0) {
            if (!cur_client_.connected()) {
                break;
            }
            delay(5);
            continue;
        }
        req_buf[req_len++] = (char)c;
        req_buf[req_len] = '\0';
        hdr_end = std::strstr(req_buf, "\r\n\r\n");
        if (hdr_end != nullptr) {
            break;
        }
    }

    if (hdr_end == nullptr) {
        cur_client_.stop();
        return;
    }

    /* Parse request line: METHOD /path?query HTTP/1.1 */
    char *line_end = std::strstr(req_buf, "\r\n");
    if (line_end == nullptr) {
        cur_client_.stop();
        return;
    }
    *line_end = '\0';

    char *sp1 = std::strchr(req_buf, ' ');
    char *sp2 = (sp1 != nullptr) ? std::strchr(sp1 + 1, ' ') : nullptr;
    if (sp1 == nullptr || sp2 == nullptr) {
        cur_client_.stop();
        return;
    }
    *sp1 = '\0';
    *sp2 = '\0';

    if (std::strcmp(req_buf, "POST") == 0) cur_method_ = HTTP_POST;
    else if (std::strcmp(req_buf, "PUT") == 0) cur_method_ = HTTP_PUT;
    else if (std::strcmp(req_buf, "DELETE") == 0) cur_method_ = HTTP_DELETE;
    else cur_method_ = HTTP_GET;

    const char *raw_target = sp1 + 1;
    const char *qmark = std::strchr(raw_target, '?');
    if (qmark != nullptr) {
        cur_uri_.concat(raw_target, (unsigned int)(qmark - raw_target));
        parseQueryArgs(String(qmark + 1));
    } else {
        cur_uri_ = raw_target;
    }

    /* Parse Content-Length and read POST body if present. */
    size_t content_len = 0U;
    const char *cl = std::strstr(line_end + 2, "Content-Length:");
    if (cl == nullptr) {
        cl = std::strstr(line_end + 2, "content-length:");
    }
    if (cl != nullptr && cl < hdr_end) {
        content_len = (size_t)std::strtoul(cl + 15, nullptr, 10);
        if (content_len > 1024U) {
            content_len = 1024U;
        }
    }
    if (content_len > 0U && cur_method_ == HTTP_POST) {
        char body[1025];
        size_t got = 0U;
        uint32_t bstart = millis();
        while (got < content_len && (uint32_t)(millis() - bstart) < 2000U) {
            int n = cur_client_.read(reinterpret_cast<uint8_t *>(body + got), content_len - got);
            if (n > 0) {
                got += (size_t)n;
            } else if (!cur_client_.connected()) {
                break;
            } else {
                delay(5);
            }
        }
        body[got] = '\0';
        parseQueryArgs(String(body));
    }

    /* Dispatch matching route. */
    bool handled = false;
    for (size_t i = 0U; i < route_count_; i++) {
        if (routes_[i].uri == cur_uri_ &&
            (routes_[i].method == HTTP_ANY || routes_[i].method == cur_method_)) {
            if (routes_[i].fn != nullptr) {
                routes_[i].fn();
            } else if (routes_[i].fn_arg != nullptr) {
                routes_[i].fn_arg(routes_[i].arg);
            }
            handled = true;
            break;
        }
    }

    if (!handled) {
        if (not_found_fn_ != nullptr) {
            not_found_fn_();
        } else if (not_found_arg_fn_ != nullptr) {
            not_found_arg_fn_(not_found_arg_);
        } else {
            send(404, "text/plain", "Not Found");
        }
    } else if (!response_sent_) {
        send(200, "text/plain", "OK");
    }

    cur_client_.stop();
}
