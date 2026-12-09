#ifndef AC79_LIB_WIFIMANAGER_H
#define AC79_LIB_WIFIMANAGER_H

#include <Arduino.h>

/**
 * ESP32 WiFiManager-compatible Wi-Fi provisioning library.
 * Stores SSID/password in Preferences ("wifi_cfg") and provides an HTTP
 * configuration portal built on WebServer + WiFi.
 */
class WiFiManager {
public:
    WiFiManager() = default;

    void setConnectTimeout(uint32_t timeout_ms) { connect_timeout_ms_ = timeout_ms; }
    void setConfigPortalTimeout(uint32_t timeout_ms) { portal_timeout_ms_ = timeout_ms; }

    /**
     * Try connecting with saved Preferences credentials first (or fallback SSID/pwd).
     * If none exist or connection fails and start_portal is true, starts SoftAP web portal.
     */
    bool autoConnect(const char *ap_name = "AC79-Setup",
                     const char *ap_password = nullptr,
                     const char *fallback_ssid = nullptr,
                     const char *fallback_pwd = nullptr,
                     bool start_portal = false);

    /**
     * Start blocking HTTP configuration portal on port 80 until credentials are
     * submitted or portal_timeout_ms_ expires.
     */
    bool startConfigPortal(const char *ap_name = "AC79-Setup",
                           const char *ap_password = nullptr);

    bool saveCredentials(const char *ssid, const char *password);
    bool loadCredentials(String &ssid_out, String &pwd_out);
    void resetSettings(void);

private:
    static void handleRootThunk(void *arg);
    static void handleSaveThunk(void *arg);
    static void handleNotFoundThunk(void *arg);

    void handleRoot(void);
    void handleSave(void);
    void handleNotFound(void);

    WebServer server_{80U};
    uint32_t connect_timeout_ms_ = 25000U;
    uint32_t portal_timeout_ms_ = 180000U;
    bool creds_submitted_ = false;
    String pending_ssid_;
    String pending_pwd_;
};

#endif /* AC79_LIB_WIFIMANAGER_H */
