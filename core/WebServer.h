#ifndef AC79_CORE_WEBSERVER_H
#define AC79_CORE_WEBSERVER_H

#include "WiFi.h"
#include "WString.h"
#include <stddef.h>
#include <stdint.h>

enum HTTPMethod {
    HTTP_ANY  = 0,
    HTTP_GET  = 1,
    HTTP_POST = 2,
    HTTP_PUT  = 3,
    HTTP_DELETE = 4,
};

/**
 * ESP32-compatible lightweight HTTP/1.1 WebServer built on WiFiServer.
 */
class WebServer {
public:
    typedef void (*THandlerFunction)(void);
    typedef void (*THandlerArgFunction)(void *arg);

    explicit WebServer(uint16_t port = 80U);
    ~WebServer();

    void begin(void);
    void begin(uint16_t port);
    void stop(void);
    void handleClient(void);

    void on(const char *uri, THandlerFunction handler);
    void on(const char *uri, HTTPMethod method, THandlerFunction handler);
    void on(const char *uri, HTTPMethod method, THandlerArgFunction handler, void *arg);
    void onNotFound(THandlerFunction handler);
    void onNotFound(THandlerArgFunction handler, void *arg);

    void sendHeader(const String &name, const String &value, bool first = false);
    void send(int code, const char *content_type = "text/plain", const String &content = "");
    void send(int code, const char *content_type, const char *content);

    String uri(void) const { return cur_uri_; }
    HTTPMethod method(void) const { return cur_method_; }
    int args(void) const { return (int)arg_count_; }
    String arg(const char *name) const;
    String arg(int i) const;
    String argName(int i) const;
    bool hasArg(const char *name) const;

    static String urlDecode(const String &text);

private:
    enum { MAX_ROUTES = 16, MAX_ARGS = 16, MAX_RESP_HEADERS = 8 };

    struct Route {
        String uri;
        HTTPMethod method;
        THandlerFunction fn;
        THandlerArgFunction fn_arg;
        void *arg;
    };

    struct ArgPair {
        String key;
        String value;
    };

    void parseQueryArgs(const String &query);
    void clearRequestState(void);

    uint16_t port_;
    WiFiServer server_;
    WiFiClient cur_client_;
    bool running_ = false;
    bool response_sent_ = false;

    Route routes_[MAX_ROUTES];
    size_t route_count_ = 0U;
    THandlerFunction not_found_fn_ = nullptr;
    THandlerArgFunction not_found_arg_fn_ = nullptr;
    void *not_found_arg_ = nullptr;

    String cur_uri_;
    HTTPMethod cur_method_ = HTTP_GET;
    ArgPair args_[MAX_ARGS];
    size_t arg_count_ = 0U;

    String resp_headers_[MAX_RESP_HEADERS];
    size_t resp_header_count_ = 0U;
};

#endif /* AC79_CORE_WEBSERVER_H */
