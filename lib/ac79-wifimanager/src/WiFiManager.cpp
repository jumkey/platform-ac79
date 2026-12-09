#include "WiFiManager.h"
#include <cstring>

static const char *kWifiPrefsNs = "wifi_cfg";

static void append_html_escaped(String &dst, const String &src)
{
    const char *s = src.c_str();
    size_t n = src.length();
    for (size_t i = 0U; i < n; i++) {
        char c = s[i];
        if (c == '&') dst += "&amp;";
        else if (c == '<') dst += "&lt;";
        else if (c == '>') dst += "&gt;";
        else if (c == '"') dst += "&quot;";
        else if (c == '\'') dst += "&#39;";
        else dst += c;
    }
}

static void process_captive_dns(WiFiUDP &dns, IPAddress ap_ip)
{
    for (int burst = 0; burst < 4; burst++) {
        int plen = dns.parsePacket();
        if (plen <= 0) {
            break;
        }
        if (plen < 12 || plen > 256) {
            dns.flush();
            continue;
        }

        uint8_t buf[280];
        int got = dns.read(buf, (size_t)plen);
        if (got < 12) {
            continue;
        }
        /* Standard query (QR=0) with at least 1 question. */
        uint16_t qdcount = (uint16_t)(((uint16_t)buf[4] << 8) | buf[5]);
        if ((buf[2] & 0x80U) != 0U || qdcount == 0U) {
            continue;
        }

        int pos = 12;
        while (pos < got && buf[pos] != 0U) {
            uint8_t lab_len = buf[pos];
            if ((lab_len & 0xC0U) != 0U) {
                pos += 2;
                break;
            }
            pos += 1 + (int)lab_len;
        }
        if (pos < got && buf[pos] == 0U) {
            pos++;
        }
        int q_end = pos + 4;
        if (q_end > got || q_end + 16 > (int)sizeof(buf)) {
            continue;
        }

        buf[2] = 0x84U; /* QR=1, AA=1 */
        buf[3] = 0x00U;
        buf[4] = 0x00U;
        buf[5] = 0x01U; /* QDCOUNT=1 */
        buf[6] = 0x00U;
        buf[7] = 0x01U; /* ANCOUNT=1 */
        buf[8] = 0x00U;
        buf[9] = 0x00U;
        buf[10] = 0x00U;
        buf[11] = 0x00U;

        uint8_t *ans = buf + q_end;
        ans[0] = 0xC0U;
        ans[1] = 0x0CU; /* Pointer to QNAME at offset 12 */
        ans[2] = 0x00U;
        ans[3] = 0x01U; /* TYPE A */
        ans[4] = 0x00U;
        ans[5] = 0x01U; /* CLASS IN */
        ans[6] = 0x00U;
        ans[7] = 0x00U;
        ans[8] = 0x00U;
        ans[9] = 0x3CU; /* TTL 60s */
        ans[10] = 0x00U;
        ans[11] = 0x04U; /* RDLENGTH 4 */
        ans[12] = ap_ip[0];
        ans[13] = ap_ip[1];
        ans[14] = ap_ip[2];
        ans[15] = ap_ip[3];

        if (dns.beginPacket(dns.remoteIP(), dns.remotePort())) {
            dns.write(buf, (size_t)(q_end + 16));
            (void)dns.endPacket();
        }
    }
}

bool WiFiManager::loadCredentials(String &ssid_out, String &pwd_out)
{
    Preferences prefs;
    if (!prefs.begin(kWifiPrefsNs, true)) {
        return false;
    }
    ssid_out = prefs.getString("ssid", "");
    pwd_out = prefs.getString("pwd", "");
    prefs.end();
    return ssid_out.length() > 0U;
}

bool WiFiManager::saveCredentials(const char *ssid, const char *password)
{
    if (ssid == nullptr || ssid[0] == '\0') {
        return false;
    }
    Preferences prefs;
    if (!prefs.begin(kWifiPrefsNs, false)) {
        return false;
    }
    prefs.putString("ssid", ssid);
    prefs.putString("pwd", (password != nullptr) ? password : "");
    prefs.end();
    return true;
}

void WiFiManager::resetSettings(void)
{
    Preferences prefs;
    if (prefs.begin(kWifiPrefsNs, false)) {
        prefs.clear();
        prefs.end();
    }
}

void WiFiManager::handleRootThunk(void *arg)
{
    static_cast<WiFiManager *>(arg)->handleRoot();
}

void WiFiManager::handleSaveThunk(void *arg)
{
    static_cast<WiFiManager *>(arg)->handleSave();
}

void WiFiManager::handleNotFoundThunk(void *arg)
{
    static_cast<WiFiManager *>(arg)->handleNotFound();
}

void WiFiManager::handleRoot(void)
{
    int16_t n = WiFi.scanComplete();
    String html;
    html.reserve(1536U);
    html += "<!DOCTYPE html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>AC79 WiFi Setup</title>"
            "<style>body{font-family:sans-serif;max-width:420px;margin:24px auto;padding:0 16px}"
            "input,button{width:100%;padding:10px;margin:6px 0;box-sizing:border-box}"
            ".ap{background:#f2f4f7;border:1px solid #d0d7de;text-align:left;cursor:pointer}</style>"
            "<script>function pick(s){document.getElementById('ssid').value=s;}</script>"
            "</head><body>"
            "<h2>AC79 Wi-Fi 配网</h2>"
            "<form method='POST' action='/save'>"
            "SSID:<br><input id='ssid' name='ssid' maxlength='32' required><br>"
            "Password:<br><input name='pwd' type='password' maxlength='63'><br>"
            "<button type='submit'>Save &amp; Connect</button></form>";

    if (n > 0) {
        html += "<h3>点击选择热点</h3>";
        for (int16_t i = 0; i < n; i++) {
            String ap_ssid = WiFi.SSID((uint8_t)i);
            if (ap_ssid.length() == 0U) {
                continue;
            }
            html += "<button type='button' class='ap' onclick=\"pick(this.getAttribute('data-s'))\" data-s=\"";
            append_html_escaped(html, ap_ssid);
            html += "\">";
            append_html_escaped(html, ap_ssid);
            html += " (";
            html += (long)WiFi.RSSI((uint8_t)i);
            html += " dBm)</button>";
        }
    }
    html += "</body></html>";
    server_.send(200, "text/html; charset=utf-8", html);
}

void WiFiManager::handleSave(void)
{
    if (!server_.hasArg("ssid") || server_.arg("ssid").length() == 0U) {
        server_.send(400, "text/plain", "Missing ssid");
        return;
    }
    pending_ssid_ = server_.arg("ssid");
    pending_pwd_ = server_.arg("pwd");
    saveCredentials(pending_ssid_.c_str(), pending_pwd_.c_str());
    creds_submitted_ = true;
    server_.send(200, "text/html; charset=utf-8",
                 "<html><body><h3>Saved! Connecting to Wi-Fi...</h3></body></html>");
}

void WiFiManager::handleNotFound(void)
{
    server_.sendHeader("Location", "/");
    server_.send(302, "text/plain", "Redirecting");
}

bool WiFiManager::startConfigPortal(const char *ap_name, const char *ap_password)
{
    creds_submitted_ = false;
    pending_ssid_.clear();
    pending_pwd_.clear();

    if (!WiFi.isConnected()) {
        Serial.println("[WM] Scanning nearby Wi-Fi networks...");
        int16_t found = WiFi.scanNetworks(3000U);
        Serial.printf("[WM] Found %d networks\n", (int)found);
    }

    Serial.printf("[WM] Starting SoftAP config portal: %s\n",
                  (ap_name != nullptr) ? ap_name : "AC79-Setup");
    if (!WiFi.softAP((ap_name != nullptr) ? ap_name : "AC79-Setup", ap_password)) {
        Serial.println("[WM] WiFi.softAP failed");
        return false;
    }

    WiFiUDP dns_udp;
    bool dns_ok = (dns_udp.begin(53U) != 0U);

    server_.on("/", HTTP_GET, handleRootThunk, this);
    server_.on("/save", HTTP_POST, handleSaveThunk, this);
    server_.onNotFound(handleNotFoundThunk, this);
    server_.begin();

    IPAddress ap_ip = WiFi.softAPIP();
    Serial.print("[WM] Portal ready at http://");
    Serial.println(ap_ip);
    if (dns_ok) {
        Serial.println("[WM] Captive Portal DNS listening on UDP :53");
    }

    uint32_t start = millis();
    while (!creds_submitted_ && (uint32_t)(millis() - start) < portal_timeout_ms_) {
        if (dns_ok) {
            process_captive_dns(dns_udp, ap_ip);
        }
        server_.handleClient();
        delay(10);
    }

    if (dns_ok) {
        dns_udp.stop();
    }
    server_.stop();
    WiFi.softAPdisconnect(false);

    if (!creds_submitted_) {
        Serial.println("[WM] Config portal timed out");
        return false;
    }

    Serial.printf("[WM] Connecting to configured SSID: %s\n", pending_ssid_.c_str());
    return WiFi.begin(pending_ssid_.c_str(), pending_pwd_.c_str(), connect_timeout_ms_) == WL_CONNECTED;
}

bool WiFiManager::autoConnect(const char *ap_name, const char *ap_password,
                              const char *fallback_ssid, const char *fallback_pwd,
                              bool start_portal)
{
    String ssid, pwd;
    if (loadCredentials(ssid, pwd)) {
        Serial.printf("[WM] Connecting with saved SSID: %s\n", ssid.c_str());
        if (WiFi.begin(ssid.c_str(), pwd.c_str(), connect_timeout_ms_) == WL_CONNECTED) {
            return true;
        }
        Serial.println("[WM] Saved Wi-Fi connect failed");
    }

    if (fallback_ssid != nullptr && fallback_ssid[0] != '\0') {
        Serial.printf("[WM] Connecting with fallback SSID: %s\n", fallback_ssid);
        if (WiFi.begin(fallback_ssid, (fallback_pwd != nullptr) ? fallback_pwd : "",
                       connect_timeout_ms_) == WL_CONNECTED) {
            return true;
        }
    }

    if (start_portal) {
        return startConfigPortal(ap_name, ap_password);
    }
    return false;
}
