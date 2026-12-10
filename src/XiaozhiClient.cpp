#include "XiaozhiClient.h"

#include <ArduinoJson.h>
#include "osal.h"
#include "task.h"

#include <cstdio>
#include <cstring>

#ifndef XIAOZHI_OTA_URL
#define XIAOZHI_OTA_URL "https://api.tenclass.net/xiaozhi/ota/"
#endif

static const uint16_t kVolumeLevels[] = { 4096U, 8192U, 12288U, 16384U };

bool XiaozhiClient::begin(const char *client_id, const char *ota_url)
{
    if (initialized_) {
        return true;
    }

    uint8_t mac[6] = {0};
    WiFi.macAddress(mac);
    snprintf(mac_str_, sizeof(mac_str_), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    if (client_id != nullptr && client_id[0] != '\0') {
        snprintf(client_id_, sizeof(client_id_), "%s", client_id);
    } else {
        snprintf(client_id_, sizeof(client_id_), "ac79-xiaodu-default");
    }

    const char *url = (ota_url != nullptr && ota_url[0] != '\0') ? ota_url : XIAOZHI_OTA_URL;
    snprintf(ota_url_, sizeof(ota_url_), "%s", url);

    tx_queue_ = xQueueCreate(12U, sizeof(OpusPacket));
    rx_queue_ = xQueueCreate(48U, sizeof(OpusPacket));
    if (tx_queue_ == nullptr || rx_queue_ == nullptr) {
        Serial.println("[XZ] Failed to allocate Opus FreeRTOS queues");
        return false;
    }

    /*
     * Dedicated 32 KiB stacks (8192 words) for fixed-point Opus VAR_ARRAYS
     * encoder and decoder so main arduino_app never overflows.
     */
    thread_fork("xz_mic", 8, 8192, 0U, nullptr, micTaskEntry, this);
    thread_fork("xz_spk", 14, 8192, 0U, nullptr, spkTaskEntry, this);

    initialized_ = true;
    return true;
}

const char *XiaozhiClient::stateName(void) const
{
    switch (state_) {
    case XZ_IDLE:       return "IDLE";
    case XZ_CONNECTING: return "CONNECTING";
    case XZ_LISTENING:  return "LISTENING";
    case XZ_SPEAKING:   return "SPEAKING";
    default:            return "UNKNOWN";
    }
}

const char *XiaozhiClient::listenModeName(void) const
{
    switch (listen_mode_) {
    case XZ_MODE_REALTIME: return "realtime";
    case XZ_MODE_AUTO:     return "auto";
    case XZ_MODE_MANUAL:   return "manual";
    default:               return "realtime";
    }
}

void XiaozhiClient::setListenMode(XiaozhiListenMode mode)
{
    listen_mode_ = mode;
    Serial.printf("[XZ] listen mode -> %s\n", listenModeName());
}

XiaozhiListenMode XiaozhiClient::cycleListenMode(void)
{
    XiaozhiListenMode next = XZ_MODE_REALTIME;
    if (listen_mode_ == XZ_MODE_REALTIME) {
        next = XZ_MODE_AUTO;
    } else if (listen_mode_ == XZ_MODE_AUTO) {
        next = XZ_MODE_MANUAL;
    }
    setListenMode(next);
    return next;
}

void XiaozhiClient::setVolume(uint16_t volume)
{
    if (volume > 16384U) {
        volume = 16384U;
    }
    volume_ = volume;
    Audio.setVolume(volume_);
}

uint8_t XiaozhiClient::volumePercent(void) const
{
    uint32_t pct = ((uint32_t)volume_ * 100U + 8192U) / 16384U;
    return (pct > 100U) ? 100U : (uint8_t)pct;
}

void XiaozhiClient::setVolumePercent(int percent)
{
    if (percent < 0) {
        percent = 0;
    } else if (percent > 100) {
        percent = 100;
    }
    uint16_t raw = (uint16_t)(((uint32_t)percent * 16384U + 50U) / 100U);
    setVolume(raw);
}

uint16_t XiaozhiClient::cycleVolume(void)
{
    size_t n = sizeof(kVolumeLevels) / sizeof(kVolumeLevels[0]);
    size_t next = 0U;
    for (size_t i = 0U; i < n; i++) {
        if (volume_ == kVolumeLevels[i]) {
            next = (i + 1U) % n;
            break;
        }
    }
    setVolume(kVolumeLevels[next]);
    return volume_;
}

void XiaozhiClient::setWakeWordEngine(WakeWordEngine *kws)
{
    kws_ = kws;
    wake_triggered_ = false;
    if (kws_ != nullptr) {
        kws_->reset();
    }
}

void XiaozhiClient::setWakeWordEnabled(bool enabled)
{
    kws_enabled_ = enabled;
    if (!enabled) {
        wake_triggered_ = false;
    }
}

void XiaozhiClient::setWakeWordPaused(bool paused)
{
    kws_paused_ = paused;
    if (paused) {
        wake_triggered_ = false;
        /* Give xz_mic task up to 150 ms to release Mic cleanly. */
        uint32_t t0 = millis();
        while (Mic.isActive() && !listening_ && (uint32_t)(millis() - t0) < 150U) {
            delay(5);
        }
    } else if (kws_ != nullptr) {
        kws_->reset();
    }
}

bool XiaozhiClient::isWakeWordArmed(void) const
{
    return (kws_ != nullptr) && kws_enabled_ && !kws_paused_ && kws_->isArmed();
}

bool XiaozhiClient::isConnected(void)
{
    return ws_.isConnected();
}

void XiaozhiClient::playChime(uint32_t freq1_hz, uint32_t freq2_hz, uint32_t dur_ms)
{
    if (state_ == XZ_SPEAKING || spk_busy_) {
        return;
    }
    uint32_t sr = target_dac_sr_;
    if (sr != 16000U && sr != 24000U) {
        sr = 16000U;
    }
    if (!Audio.begin(sr, volume_)) {
        return;
    }
    if (freq1_hz > 0U) {
        Audio.playTone(freq1_hz, dur_ms, 14000);
    }
    if (freq2_hz > 0U) {
        Audio.playTone(freq2_hz, dur_ms, 14000);
    }
    Audio.setMuted(true);
}

bool XiaozhiClient::fetchOta(void)
{
    if (!WiFi.isConnected()) {
        Serial.println("[XZ] OTA skipped: Wi-Fi not connected");
        return false;
    }

    /* Refresh MAC in case WiFi just brought up the interface. */
    uint8_t mac[6] = {0};
    WiFi.macAddress(mac);
    snprintf(mac_str_, sizeof(mac_str_), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    JsonDocument req;
    req["version"] = 2;
    req["chip_model_name"] = "AC791N";
    req["mac_address"] = mac_str_;
    req["uuid"] = client_id_;
    JsonObject app = req["application"].to<JsonObject>();
    app["name"] = "ac79-xiaodu";
    app["version"] = "0.2.0";
    JsonObject brd = req["board"].to<JsonObject>();
    brd["type"] = "xiaodu-pcb";
    brd["name"] = "Xiaodu PCB";
    brd["mac"] = mac_str_;

    String body;
    serializeJson(req, body);

    HTTPClient http;
    if (!http.begin(ota_url_)) {
        Serial.println("[XZ] OTA HTTPClient::begin failed");
        return false;
    }
    http.setInsecure(true);
    http.setTimeout(10000U);
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Device-Id", mac_str_);
    http.addHeader("Client-Id", client_id_);
    http.addHeader("Accept-Language", "zh-CN");
    http.addHeader("User-Agent", "ac79-xiaodu/0.2.0");

    int status = http.POST(body);
    String resp = http.getString();
    http.end();

    last_ota_retry_ms_ = millis();

    if (status != 200) {
        Serial.printf("[XZ] OTA HTTP status=%d len=%u\n", status, (unsigned)resp.length());
        return false;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (err) {
        Serial.printf("[XZ] OTA JSON error=%s\n", err.c_str());
        return false;
    }

    const char *ws_url = doc["websocket"]["url"] | "";
    const char *ws_token = doc["websocket"]["token"] | "";
    const char *act_code = doc["activation"]["code"] | "";
    const char *act_msg = doc["activation"]["message"] | "";

    snprintf(ws_url_, sizeof(ws_url_), "%s", ws_url);
    snprintf(ws_token_, sizeof(ws_token_), "%s", ws_token);
    snprintf(activation_code_, sizeof(activation_code_), "%s", act_code);
    snprintf(activation_msg_, sizeof(activation_msg_), "%s", act_msg);
    stats_.ota_ok++;

    if (activation_code_[0] != '\0') {
        Serial.printf("[XZ] ACTIVATION REQUIRED! code=%s msg=%s\n",
                      activation_code_, activation_msg_);
        playChime(660U, 880U, 120U);
    } else {
        Serial.printf("[XZ] OTA OK: ws_url=%s\n", ws_url_);
    }

    return (ws_url_[0] != '\0');
}

bool XiaozhiClient::sendJson(const String &payload)
{
    if (!ws_.isConnected()) {
        return false;
    }
    bool ok = ws_.sendText(payload);
    if (ok) {
        last_ws_activity_ms_ = millis();
    }
    return ok;
}

bool XiaozhiClient::connect(void)
{
    if (!WiFi.isConnected()) {
        Serial.println("[XZ] connect failed: Wi-Fi disconnected");
        return false;
    }
    if (ws_url_[0] == '\0' && !fetchOta()) {
        return false;
    }

    disconnect();
    state_ = XZ_CONNECTING;

    ws_.clearHeaders();
    ws_.setInsecure(true);
    ws_.setTimeout(10000U);
    if (ws_token_[0] != '\0') {
        String auth = String("Bearer ") + ws_token_;
        ws_.setHeader("Authorization", auth.c_str());
    }
    ws_.setHeader("Protocol-Version", "1");
    ws_.setHeader("Device-Id", mac_str_);
    ws_.setHeader("Client-Id", client_id_);

    Serial.printf("[XZ] Connecting WSS: %s\n", ws_url_);
    if (!ws_.connect(ws_url_)) {
        Serial.println("[XZ] WSS connect failed");
        state_ = XZ_IDLE;
        return false;
    }

    JsonDocument hello;
    hello["type"] = "hello";
    hello["version"] = 1;
    hello["transport"] = "websocket";
    JsonObject feat = hello["features"].to<JsonObject>();
    feat["mcp"] = true;
    JsonObject ap = hello["audio_params"].to<JsonObject>();
    ap["format"] = "opus";
    ap["sample_rate"] = 16000;
    ap["channels"] = 1;
    ap["frame_duration"] = 60;

    String hello_str;
    serializeJson(hello, hello_str);
    if (!sendJson(hello_str)) {
        Serial.println("[XZ] WSS send hello failed");
        disconnect();
        return false;
    }

    /* Wait up to 8 seconds for server hello response. */
    uint32_t deadline = millis() + 8000U;
    bool got_hello = false;
    while ((int32_t)(deadline - millis()) > 0) {
        uint8_t op = 0U;
        size_t rx_len = 0U;
        int r = ws_.readMessage(&op, ws_rx_buf_, sizeof(ws_rx_buf_) - 1U, &rx_len, 200U);
        if (r < 0) {
            break;
        }
        if (r == 1 && op == WS_OP_TEXT) {
            ws_rx_buf_[rx_len] = '\0';
            handleTextMessage(reinterpret_cast<const char *>(ws_rx_buf_), rx_len);
            if (session_id_[0] != '\0') {
                got_hello = true;
                break;
            }
        }
    }

    if (!got_hello) {
        Serial.println("[XZ] WSS hello timeout");
        disconnect();
        return false;
    }

    stats_.ws_connects++;
    ws_.setTimeout(3000U);
    state_ = XZ_IDLE;
    last_ws_activity_ms_ = millis();
    Serial.printf("[XZ] Connected! session_id=%s server_sr=%u\n",
                  session_id_, (unsigned)target_dac_sr_);
    return true;
}

void XiaozhiClient::disconnect(void)
{
    listening_ = false;
    auto_continued_ = false;
    speech_frames_ = 0U;
    accept_rx_audio_ = false;
    tts_eof_ = false;
    abort_seq_++;
    if (tx_queue_ != nullptr) {
        xQueueReset(tx_queue_);
    }
    if (rx_queue_ != nullptr) {
        xQueueReset(rx_queue_);
        OpusPacket sentinel;
        sentinel.len = 0U;
        (void)xQueueSend(rx_queue_, &sentinel, 0);
    }
    Audio.flush();
    Audio.setMuted(true);
    ws_.close();
    session_id_[0] = '\0';
    state_ = XZ_IDLE;
}

bool XiaozhiClient::startListening(bool play_chime)
{
    if (!ws_.isConnected()) {
        if (!connect()) {
            return false;
        }
    }

    if (state_ == XZ_SPEAKING || spk_busy_) {
        abortSpeaking("user_interrupt");
    }

    xQueueReset(tx_queue_);
    if (play_chime) {
        playChime(880U, 1320U, 70U);
        delay(50);
    }

    JsonDocument msg;
    msg["session_id"] = session_id_;
    msg["type"] = "listen";
    msg["state"] = "start";
    msg["mode"] = listenModeName();

    String out;
    serializeJson(msg, out);
    if (!sendJson(out)) {
        Serial.println("[XZ] send listen start failed");
        disconnect();
        return false;
    }

    auto_continued_ = !play_chime;
    speech_frames_ = 0U;
    listening_ = true;
    state_ = XZ_LISTENING;
    Serial.printf("[XZ] Listening (%s)...\n", listenModeName());
    return true;
}

void XiaozhiClient::stopListening(void)
{
    if (!listening_ && state_ != XZ_LISTENING) {
        return;
    }
    listening_ = false;
    auto_continued_ = false;
    speech_frames_ = 0U;

    if (ws_.isConnected()) {
        JsonDocument msg;
        msg["session_id"] = session_id_;
        msg["type"] = "listen";
        msg["state"] = "stop";
        String out;
        serializeJson(msg, out);
        (void)sendJson(out);
    }

    state_ = XZ_IDLE;
    playChime(660U, 0U, 60U);
    Serial.println("[XZ] Listen stopped, waiting for response...");
}

void XiaozhiClient::abortSpeaking(const char *reason)
{
    listening_ = false;
    auto_continued_ = false;
    speech_frames_ = 0U;
    accept_rx_audio_ = false;
    tts_eof_ = false;
    abort_seq_++;
    if (rx_queue_ != nullptr) {
        xQueueReset(rx_queue_);
        OpusPacket sentinel;
        sentinel.len = 0U;
        (void)xQueueSend(rx_queue_, &sentinel, 0);
    }
    Audio.flush();
    Audio.setMuted(true);

    if (ws_.isConnected()) {
        JsonDocument msg;
        msg["session_id"] = session_id_;
        msg["type"] = "abort";
        if (reason != nullptr && reason[0] != '\0') {
            msg["reason"] = reason;
        }
        String out;
        serializeJson(msg, out);
        (void)sendJson(out);
    }

    state_ = XZ_IDLE;
    Serial.printf("[XZ] Aborted (%s)\n", (reason != nullptr) ? reason : "none");
}

void XiaozhiClient::toggleTalk(void)
{
    switch (state_) {
    case XZ_IDLE:
        (void)startListening();
        break;
    case XZ_LISTENING:
        if (auto_continued_) {
            auto_continued_ = false;
            listening_ = false;
            xQueueReset(tx_queue_);
            playChime(880U, 1320U, 70U);
            delay(50);
            Mic.flush();
            speech_frames_ = 0U;
            listening_ = true;
            Serial.println("[XZ] K6 fresh listening turn");
        } else {
            stopListening();
        }
        break;
    case XZ_SPEAKING:
        abortSpeaking("user_interrupt");
        delay(20);
        (void)startListening();
        break;
    default:
        break;
    }
}

static void build_mcp_device_status_json(const XiaozhiClient &xz, String &out)
{
    uint16_t vbat_raw = 0U;
    uint32_t vbat_mv = Power.batteryMillivolts(&vbat_raw);
    char ip_buf[20] = {0};
    (void)WiFi.localIP(ip_buf, sizeof(ip_buf));

    JsonDocument st;
    JsonObject spk = st["audio_speaker"].to<JsonObject>();
    spk["volume"] = xz.volumePercent();

    JsonObject bat = st["battery"].to<JsonObject>();
    bat["level"] = Power.batteryPercent();
    bat["voltage_mv"] = vbat_mv;
    bat["charging"] = Power.isCharging();

    st["listen_mode"] = xz.listenModeName();
    st["state"] = xz.stateName();
    st["free_heap"] = Power.freeHeap();

    JsonObject net = st["network"].to<JsonObject>();
    net["type"] = "wifi";
    net["ssid"] = WiFi.SSID();
    net["rssi"] = WiFi.RSSI();
    net["ip"] = ip_buf;

    out = "";
    serializeJson(st, out);
}

static void populate_mcp_tools(JsonArray tools)
{
    {
        JsonObject t = tools.add<JsonObject>();
        t["name"] = "self.get_device_status";
        t["description"] = "Get real-time device status including audio speaker volume (0-100), battery level and charging state, listen mode (realtime/auto/manual), Wi-Fi info, and free heap.";
        JsonObject schema = t["inputSchema"].to<JsonObject>();
        schema["type"] = "object";
        schema["properties"].to<JsonObject>();
    }
    {
        JsonObject t = tools.add<JsonObject>();
        t["name"] = "self.audio_speaker.set_volume";
        t["description"] = "Set the volume of the audio speaker (0 to 100). If the current volume is unknown, call self.get_device_status first.";
        JsonObject schema = t["inputSchema"].to<JsonObject>();
        schema["type"] = "object";
        JsonObject props = schema["properties"].to<JsonObject>();
        JsonObject vol = props["volume"].to<JsonObject>();
        vol["type"] = "integer";
        vol["minimum"] = 0;
        vol["maximum"] = 100;
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("volume");
    }
    {
        JsonObject t = tools.add<JsonObject>();
        t["name"] = "self.battery.get_status";
        t["description"] = "Get the device battery percentage (0-100), voltage in millivolts, and charging state.";
        JsonObject schema = t["inputSchema"].to<JsonObject>();
        schema["type"] = "object";
        schema["properties"].to<JsonObject>();
    }
    {
        JsonObject t = tools.add<JsonObject>();
        t["name"] = "self.audio.set_listen_mode";
        t["description"] = "Switch the voice assistant listening mode: 'realtime' (full-duplex AEC barge-in), 'auto' (continuous multi-turn), or 'manual' (button or wake word per turn).";
        JsonObject schema = t["inputSchema"].to<JsonObject>();
        schema["type"] = "object";
        JsonObject props = schema["properties"].to<JsonObject>();
        JsonObject mode = props["mode"].to<JsonObject>();
        mode["type"] = "string";
        JsonArray en = mode["enum"].to<JsonArray>();
        en.add("realtime");
        en.add("auto");
        en.add("manual");
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("mode");
    }
}

void XiaozhiClient::handleTextMessage(const char *json, size_t len)
{
    (void)len;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, json);
    if (err) {
        Serial.printf("[XZ] RX bad JSON (%s): %.64s\n", err.c_str(), json);
        return;
    }

    const char *type = doc["type"] | "";
    if (std::strcmp(type, "hello") == 0) {
        const char *sid = doc["session_id"] | "";
        snprintf(session_id_, sizeof(session_id_), "%s", sid);
        uint32_t sr = doc["audio_params"]["sample_rate"] | 16000U;
        if (sr == 16000U || sr == 24000U || sr == 8000U) {
            target_dac_sr_ = sr;
        }
        return;
    }

    if (std::strcmp(type, "stt") == 0) {
        const char *text = doc["text"] | "";
        Serial.printf("[XZ][STT] %s\n", text);
        if (text[0] != '\0' && state_ == XZ_SPEAKING && listen_mode_ == XZ_MODE_REALTIME) {
            /* Instant full-duplex barge-in: stop draining old TTS audio immediately. */
            accept_rx_audio_ = false;
            tts_eof_ = false;
            abort_seq_++;
            if (rx_queue_ != nullptr) {
                xQueueReset(rx_queue_);
                OpusPacket sentinel;
                sentinel.len = 0U;
                (void)xQueueSend(rx_queue_, &sentinel, 0);
            }
            Audio.flush();
            Audio.setMuted(true);
            state_ = XZ_LISTENING;
        }
        return;
    }

    if (std::strcmp(type, "llm") == 0) {
        const char *emotion = doc["emotion"] | "";
        const char *text = doc["text"] | "";
        Serial.printf("[XZ][LLM] (%s) %s\n", emotion, text);
        return;
    }

    if (std::strcmp(type, "tts") == 0) {
        const char *st = doc["state"] | "";
        if (std::strcmp(st, "start") == 0) {
            if (listen_mode_ != XZ_MODE_REALTIME) {
                listening_ = false;
            }
            accept_rx_audio_ = true;
            tts_eof_ = false;
            spk_busy_ = true;
            state_ = XZ_SPEAKING;
            Serial.printf("[XZ][TTS] start ms=%u (duplex=%d)\n",
                          (unsigned)millis(),
                          (listen_mode_ == XZ_MODE_REALTIME) ? 1 : 0);
        } else if (std::strcmp(st, "sentence_start") == 0) {
            const char *text = doc["text"] | "";
            Serial.printf("[XZ][TTS] %s\n", text);
        } else if (std::strcmp(st, "stop") == 0) {
            accept_rx_audio_ = false;
            tts_eof_ = true;
            Serial.printf("[XZ][TTS] stop ms=%u\n", (unsigned)millis());
        }
        return;
    }

    if (std::strcmp(type, "mcp") == 0) {
        JsonVariantConst payload = doc["payload"];
        if (!payload.is<JsonObjectConst>()) {
            Serial.println("[MCP] RX missing payload object");
            return;
        }
        const char *method = payload["method"] | "";
        if (method[0] == '\0') {
            return;
        }
        JsonVariantConst id = payload["id"];
        if (id.isNull() || std::strncmp(method, "notifications/", 14) == 0) {
            Serial.printf("[MCP] notify %s\n", method);
            return;
        }

        JsonDocument resp;
        if (session_id_[0] != '\0') {
            resp["session_id"] = session_id_;
        }
        resp["type"] = "mcp";
        JsonObject rp = resp["payload"].to<JsonObject>();
        rp["jsonrpc"] = "2.0";
        rp["id"].set(id);

        if (std::strcmp(method, "initialize") == 0) {
            JsonObject res = rp["result"].to<JsonObject>();
            res["protocolVersion"] = "2024-11-05";
            JsonObject caps = res["capabilities"].to<JsonObject>();
            caps["tools"].to<JsonObject>();
            JsonObject info = res["serverInfo"].to<JsonObject>();
            info["name"] = "ac79-xiaodu";
            info["version"] = "0.2.0";
            Serial.println("[MCP] initialize -> OK");
        } else if (std::strcmp(method, "ping") == 0) {
            rp["result"].to<JsonObject>();
        } else if (std::strcmp(method, "tools/list") == 0) {
            const char *cursor = payload["params"]["cursor"] | "";
            JsonObject res = rp["result"].to<JsonObject>();
            JsonArray tools = res["tools"].to<JsonArray>();
            if (cursor[0] == '\0') {
                populate_mcp_tools(tools);
            }
            Serial.printf("[MCP] tools/list (cursor='%s') -> %u tools\n",
                          cursor, (unsigned)tools.size());
        } else if (std::strcmp(method, "tools/call") == 0) {
            const char *tool_name = payload["params"]["name"] | "";
            JsonVariantConst args = payload["params"]["arguments"];
            stats_.mcp_calls++;

            int err_code = 0;
            String err_msg;
            String result_text;

            if (std::strcmp(tool_name, "self.get_device_status") == 0) {
                build_mcp_device_status_json(*this, result_text);
            } else if (std::strcmp(tool_name, "self.audio_speaker.set_volume") == 0) {
                JsonVariantConst v = args["volume"];
                if (v.isNull() || (!v.is<int>() && !v.is<float>() && !v.is<double>())) {
                    err_code = -32602;
                    err_msg = "Missing or invalid integer parameter: volume";
                } else {
                    int pct = v.as<int>();
                    setVolumePercent(pct);
                    JsonDocument r;
                    r["success"] = true;
                    r["volume"] = volumePercent();
                    serializeJson(r, result_text);
                }
            } else if (std::strcmp(tool_name, "self.battery.get_status") == 0) {
                uint16_t vbat_raw = 0U;
                uint32_t vbat_mv = Power.batteryMillivolts(&vbat_raw);
                JsonDocument r;
                r["level"] = Power.batteryPercent();
                r["voltage_mv"] = vbat_mv;
                r["charging"] = Power.isCharging();
                serializeJson(r, result_text);
            } else if (std::strcmp(tool_name, "self.audio.set_listen_mode") == 0) {
                const char *mode = args["mode"] | "";
                if (std::strcmp(mode, "realtime") == 0) {
                    setListenMode(XZ_MODE_REALTIME);
                } else if (std::strcmp(mode, "auto") == 0) {
                    setListenMode(XZ_MODE_AUTO);
                } else if (std::strcmp(mode, "manual") == 0) {
                    setListenMode(XZ_MODE_MANUAL);
                } else {
                    err_code = -32602;
                    err_msg = "Invalid mode: expected realtime, auto, or manual";
                }
                if (err_code == 0) {
                    JsonDocument r;
                    r["success"] = true;
                    r["mode"] = listenModeName();
                    serializeJson(r, result_text);
                }
            } else {
                err_code = -32601;
                err_msg = String("Unknown tool: ") + tool_name;
            }

            if (err_code != 0) {
                JsonObject err_obj = rp["error"].to<JsonObject>();
                err_obj["code"] = err_code;
                err_obj["message"] = err_msg;
                Serial.printf("[MCP] tools/call %s -> ERR(%d): %s\n",
                              tool_name, err_code, err_msg.c_str());
            } else {
                JsonObject res = rp["result"].to<JsonObject>();
                JsonArray content = res["content"].to<JsonArray>();
                JsonObject item = content.add<JsonObject>();
                item["type"] = "text";
                item["text"] = result_text;
                res["isError"] = false;
                Serial.printf("[MCP] tools/call %s -> %s\n",
                              tool_name, result_text.c_str());
            }
        } else {
            JsonObject err_obj = rp["error"].to<JsonObject>();
            err_obj["code"] = -32601;
            err_obj["message"] = String("Method not found: ") + method;
            Serial.printf("[MCP] unknown method '%s' -> -32601\n", method);
        }

        String out;
        serializeJson(resp, out);
        (void)sendJson(out);
        return;
    }

    if (std::strcmp(type, "goodbye") == 0) {
        Serial.println("[XZ] Server sent goodbye");
        disconnect();
        return;
    }

    Serial.printf("[XZ][MSG] %.120s\n", json);
}

void XiaozhiClient::handleBinaryMessage(const uint8_t *data, size_t len)
{
    if (!accept_rx_audio_ || state_ != XZ_SPEAKING || rx_queue_ == nullptr ||
        len == 0U || len > sizeof(OpusPacket::data)) {
        return;
    }

    OpusPacket pkt;
    pkt.len = (uint16_t)len;
    std::memcpy(pkt.data, data, len);
    if (xQueueSend(rx_queue_, &pkt, 0) == pdTRUE) {
        stats_.rx_frames++;
    } else {
        stats_.rx_drops++;
        if (stats_.rx_drops == 1U || (stats_.rx_drops % 10U) == 0U) {
            Serial.printf("[XZ] rx_queue full, drops=%u\n", (unsigned)stats_.rx_drops);
        }
    }
}

void XiaozhiClient::poll(void)
{
    if (!initialized_) {
        return;
    }

    /* Handle offline wake-word trigger on main task (owns WebSocketClient). */
    if (wake_triggered_) {
        wake_triggered_ = false;
        if (WiFi.isConnected() && !needsActivation()) {
            if (state_ == XZ_SPEAKING) {
                abortSpeaking("wake_word_detected");
                delay(20);
                (void)startListening(true);
            } else if (state_ == XZ_IDLE) {
                (void)startListening(true);
            }
        }
    }

    /* Periodic OTA re-check when device is waiting for cloud activation. */
    if (needsActivation() && WiFi.isConnected() &&
        (uint32_t)(millis() - last_ota_retry_ms_) >= 15000U) {
        (void)fetchOta();
    }

    if (!ws_.isConnected()) {
        if (state_ == XZ_SPEAKING && tts_eof_) {
            if (!spk_busy_) {
                listening_ = false;
                auto_continued_ = false;
                speech_frames_ = 0U;
                if (tx_queue_ != nullptr) {
                    xQueueReset(tx_queue_);
                }
                state_ = XZ_IDLE;
                tts_eof_ = false;
                Serial.println("[XZ] state -> IDLE");
            }
            return;
        }
        if (state_ != XZ_IDLE) {
            Serial.println("[XZ] WSS disconnected unexpectedly");
            disconnect();
        } else if (listening_) {
            listening_ = false;
            auto_continued_ = false;
            speech_frames_ = 0U;
            if (tx_queue_ != nullptr) {
                xQueueReset(tx_queue_);
            }
        }
        return;
    }

    /* 1. Drain up to 4 encoded mic Opus frames per tick. */
    if (listening_ && tx_queue_ != nullptr) {
        OpusPacket pkt;
        for (int i = 0; i < 4; i++) {
            if (xQueueReceive(tx_queue_, &pkt, 0) != pdTRUE) {
                break;
            }
            if (!ws_.sendBinary(pkt.data, pkt.len)) {
                Serial.println("[XZ] WSS sendBinary failed");
                disconnect();
                return;
            }
            stats_.tx_frames++;
            last_ws_activity_ms_ = millis();
        }
    }

    /* 2. Receive up to 8 incoming WS frames with short timeout so loop stays snappy. */
    for (int i = 0; i < 8; i++) {
        uint8_t op = 0U;
        size_t rx_len = 0U;
        uint32_t to_ms = (i == 0) ? 10U : 0U;
        int r = ws_.readMessage(&op, ws_rx_buf_, sizeof(ws_rx_buf_) - 1U, &rx_len, to_ms);
        if (r < 0) {
            Serial.printf("[XZ] WSS peer closed (state=%s tx=%u rx=%u)\n",
                          stateName(), (unsigned)stats_.tx_frames, (unsigned)stats_.rx_frames);
            if (state_ == XZ_SPEAKING && tts_eof_) {
                listening_ = false;
                auto_continued_ = false;
                speech_frames_ = 0U;
                if (tx_queue_ != nullptr) {
                    xQueueReset(tx_queue_);
                }
                ws_.close();
                session_id_[0] = '\0';
            } else {
                disconnect();
            }
            return;
        }
        if (r == 0) {
            break;
        }
        last_ws_activity_ms_ = millis();
        if (op == WS_OP_TEXT) {
            ws_rx_buf_[rx_len] = '\0';
            handleTextMessage(reinterpret_cast<const char *>(ws_rx_buf_), rx_len);
        } else if (op == WS_OP_BINARY) {
            handleBinaryMessage(ws_rx_buf_, rx_len);
        }
    }

    /* 3. After TTS audio finishes draining, transition according to listen mode. */
    if (state_ == XZ_SPEAKING && tts_eof_ && !spk_busy_) {
        tts_eof_ = false;
        if (listen_mode_ == XZ_MODE_REALTIME && ws_.isConnected() && listening_) {
            state_ = XZ_LISTENING;
            Serial.println("[XZ] TTS done -> LISTENING (realtime)");
        } else if (listen_mode_ == XZ_MODE_AUTO && ws_.isConnected()) {
            state_ = XZ_IDLE;
            delay(80);
            playChime(1046U, 0U, 45U);
            delay(40);
            if (!startListening(false)) {
                listening_ = false;
                auto_continued_ = false;
                speech_frames_ = 0U;
                state_ = XZ_IDLE;
                Serial.println("[XZ] auto-continue failed -> IDLE");
            }
        } else {
            listening_ = false;
            auto_continued_ = false;
            speech_frames_ = 0U;
            state_ = XZ_IDLE;
            Serial.println("[XZ] state -> IDLE");
        }
    }

    /* 4. Periodic WebSocket PING keepalive. */
    if (ws_.isConnected() && (uint32_t)(millis() - last_ws_activity_ms_) >= 25000U) {
        (void)ws_.sendPing();
        last_ws_activity_ms_ = millis();
    }
}

void XiaozhiClient::micTaskEntry(void *arg)
{
    static_cast<XiaozhiClient *>(arg)->micTaskLoop();
}

void XiaozhiClient::spkTaskEntry(void *arg)
{
    static_cast<XiaozhiClient *>(arg)->spkTaskLoop();
}

static uint32_t isqrt_u64(uint64_t x)
{
    uint64_t res = 0U;
    uint64_t bit = 1ULL << 62;
    while (bit > x) {
        bit >>= 2;
    }
    while (bit != 0U) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

static uint32_t suppress_rf_impulses(int16_t *pcm, int n, int16_t prev_raw[4])
{
    uint32_t glitches = 0U;
    int i = 0;
    while (i < n) {
        int32_t prev1 = (i >= 1) ? (int32_t)pcm[i - 1] : (int32_t)prev_raw[3];
        int32_t bsum = 0;
        for (int p = 1; p <= 4; p++) {
            int idx = i - p;
            bsum += (idx >= 0) ? (int32_t)pcm[idx] : (int32_t)prev_raw[4 + idx];
        }
        int32_t b0 = bsum >> 2;
        int32_t ref_base = (b0 < 0) ? ((b0 < -1500) ? 0 : b0) : 0;
        int32_t pos_ref = (b0 > 0) ? b0 : 0;
        int32_t cur = (int32_t)pcm[i];
        int32_t step1 = cur - prev1;
        int32_t drop = b0 - cur;
        if (!((step1 < -1200 && drop > 1500) || (drop > 2200) ||
              (cur <= -3000 && step1 < -1200) || (cur <= -10000))) {
            i++;
            continue;
        }

        int32_t min_val = cur;
        int end = -1;
        int stable = 0;
        int limit = (i + 256 < n) ? (i + 256) : (n - 1);
        for (int j = i; j <= limit; j++) {
            int32_t v = (int32_t)pcm[j];
            if (v < min_val) {
                min_val = v;
            }
            if (j > i && v >= ref_base - 600) {
                stable++;
                if (stable >= 4) {
                    end = j - 3;
                    break;
                }
            } else {
                stable = 0;
            }
        }
        if (end < 0) {
            if ((ref_base - min_val) >= 2200) {
                end = limit;
            } else {
                i++;
                continue;
            }
        }
        int32_t depth = ref_base - min_val;
        if (depth < 2000) {
            i++;
            continue;
        }

        int win_lo = (i > 48) ? (i - 48) : 0;
        int win_hi = (end + 48 < n) ? (end + 48) : (n - 1);
        int32_t max_pos = 0;
        for (int k = win_lo; k < i; k++) {
            int32_t p = (int32_t)pcm[k] - pos_ref;
            if (p > max_pos) {
                max_pos = p;
            }
        }
        for (int k = end + 1; k <= win_hi; k++) {
            int32_t p = (int32_t)pcm[k] - pos_ref;
            if (p > max_pos) {
                max_pos = p;
            }
        }
        bool is_voice = (min_val <= -20000) ? (max_pos > 12000)
                                            : (max_pos > (depth * 35) / 100);
        if (is_voice) {
            i = end + 1;
            continue;
        }

        int s0 = (i >= 2) ? (i - 2) : 0;
        int s1 = (end + 1 < n) ? (end + 1) : (n - 1);
        int32_t v0 = (s0 > 0) ? (int32_t)pcm[s0 - 1] : (int32_t)prev_raw[3];
        if (v0 < -1500) {
            v0 = 0;
        }
        int32_t v1 = (s1 + 1 < n) ? (int32_t)pcm[s1 + 1] : v0;
        if (v1 < -1500) {
            v1 = v0;
        }
        int32_t span = (s1 - s0) + 2;
        for (int k = s0; k <= s1; k++) {
            int32_t t = (k - s0) + 1;
            pcm[k] = (int16_t)(v0 + ((v1 - v0) * t) / span);
        }
        glitches++;
        i = s1 + 1;
    }

    if (n >= 4) {
        for (int t = 0; t < 4; t++) {
            prev_raw[t] = pcm[n - 4 + t];
        }
    }
    return glitches;
}

void XiaozhiClient::micTaskLoop(void)
{
    enum { FRAME_SAMPLES = 960, AEC_BLOCK = 320 }; /* 60 ms Opus = 3 x 20 ms AEC */
    int16_t *pcm = new int16_t[FRAME_SAMPLES];
    int16_t *ref = new int16_t[FRAME_SAMPLES];
    OpusPacket *pkt = new OpusPacket();
    OpusEncoderWrapper enc;
    AcousticEchoCanceller aec;

    if (pcm == nullptr || ref == nullptr || pkt == nullptr ||
        !enc.begin(16000U, 1, 16000, 1) || !aec.begin(128U, true)) {
        Serial.println("[XZ-MIC] Opus/AEC init failed!");
        delete[] pcm;
        delete[] ref;
        delete pkt;
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    auto ensure_mic_aec = []() -> bool {
        if (Mic.isActive() && Mic.hasRef()) {
            return true;
        }
        if (Mic.isActive()) {
            Mic.end();
        }
        return Mic.beginWithRef(16000U);
    };

    bool was_listening = false;
    bool in_kws_standby = false;
    uint32_t frame_cnt = 0U;
    int16_t prev_raw[4] = { 0, 0, 0, 0 };
    for (;;) {
        if (!listening_) {
            if (was_listening) {
                was_listening = false;
                frame_cnt = 0U;
                std::memset(prev_raw, 0, sizeof(prev_raw));
                if (!isWakeWordArmed()) {
                    Mic.end();
                    in_kws_standby = false;
                }
            }

            /* Offline wake-word standby (IDLE) and AEC-assisted wake barge-in (auto SPEAKING). */
            bool can_kws = ((state_ == XZ_IDLE && !spk_busy_) ||
                            (state_ == XZ_SPEAKING && listen_mode_ == XZ_MODE_AUTO)) &&
                           !wake_triggered_ && isWakeWordArmed();
            if (can_kws) {
                if (!in_kws_standby) {
                    if (!ensure_mic_aec()) {
                        vTaskDelay(pdMS_TO_TICKS(100));
                        continue;
                    }
                    Mic.flush();
                    kws_->reset();
                    aec.reset();
                    std::memset(prev_raw, 0, sizeof(prev_raw));
                    in_kws_standby = true;
                }
                size_t got_kws = Mic.readWithRef(pcm, ref, 160U, 50U);
                bool still_kws = (state_ == XZ_IDLE) ||
                                 (state_ == XZ_SPEAKING && listen_mode_ == XZ_MODE_AUTO);
                if (got_kws == 160U && !listening_ && !kws_paused_ && still_kws) {
                    (void)suppress_rf_impulses(pcm, 160, prev_raw);
                    /* Runs 220 Hz DF2T HPF always + hardware AEC when speaker is active. */
                    aec.process(pcm, ref, pcm, 160U);
                    bool hit = kws_->feedPcm(pcm, 160U);
                    if (kws_verbose_ && kws_->hasNewEvaluation()) {
                        const KwsDetectionResult &ev = kws_->lastEvaluated();
                        kws_->clearEvaluationFlag();
                        Serial.printf("[KWS] eval tpl=%d dist=%d/%d frames=%u hit=%d\n",
                                      (int)ev.template_id, (int)ev.distance,
                                      (int)ev.threshold, (unsigned)ev.speech_frames,
                                      ev.detected ? 1 : 0);
                    }
                    if (hit) {
                        const KwsDetectionResult &res = kws_->lastResult();
                        Serial.printf("[KWS] WAKE! (%s) tpl=%d dist=%d/%d frames=%u\n",
                                      kws_->backendName(), (int)res.template_id,
                                      (int)res.distance, (int)res.threshold,
                                      (unsigned)res.speech_frames);
                        wake_triggered_ = true;
                    }
                }
                continue;
            }

            if (in_kws_standby) {
                in_kws_standby = false;
                Mic.end();
            }
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }

        if (!was_listening) {
            in_kws_standby = false;
            if (!ensure_mic_aec()) {
                Serial.println("[XZ-MIC] Mic.beginWithRef failed");
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            Mic.flush();
            enc.reset();
            aec.reset();
            frame_cnt = 0U;
            speech_frames_ = 0U;
            std::memset(prev_raw, 0, sizeof(prev_raw));
            was_listening = true;
        }

        size_t got = Mic.readWithRef(pcm, ref, FRAME_SAMPLES, 120U);
        if (!listening_) {
            continue;
        }
        if (got < FRAME_SAMPLES) {
            continue;
        }

        int32_t raw_min = 32767;
        int32_t raw_max = -32768;
        for (int i = 0; i < FRAME_SAMPLES; i++) {
            int32_t v = (int32_t)pcm[i];
            if (v < raw_min) {
                raw_min = v;
            }
            if (v > raw_max) {
                raw_max = v;
            }
        }
        uint32_t gl = suppress_rf_impulses(pcm, FRAME_SAMPLES, prev_raw);

        /* Process 60 ms Opus frame as three 20 ms AEC blocks (220 Hz HPF + NLMS + NLP). */
        for (size_t off = 0U; off < FRAME_SAMPLES; off += AEC_BLOCK) {
            aec.process(pcm + off, ref + off, pcm + off, AEC_BLOCK);
        }

        int32_t peak = 0;
        uint64_t sq_sum = 0U;
        for (int i = 0; i < FRAME_SAMPLES; i++) {
            int32_t y = (int32_t)pcm[i];
            int32_t ay = (y < 0) ? -y : y;
            if (ay > peak) peak = ay;
            sq_sum += (uint64_t)((int64_t)y * (int64_t)y);
        }

        frame_cnt++;
        uint32_t rms = isqrt_u64(sq_sum / FRAME_SAMPLES);
        if (rms >= 550U && raw_max >= 1200 && raw_min > -22000 && gl == 0U) {
            speech_frames_++;
        }
        int encoded = enc.encode(pcm, FRAME_SAMPLES, pkt->data, (int)sizeof(pkt->data));
        if (frame_cnt == 1U || (frame_cnt % 16U) == 0U) {
            const AecStats &as = aec.stats();
            Serial.printf("[XZ-MIC] f=%u rms=%u ref=%u erle=%ddB peak=%d gl=%u enc=%dB\n",
                          (unsigned)frame_cnt, (unsigned)rms,
                          (unsigned)as.ref_rms, (int)as.erle_db,
                          (int)peak, (unsigned)gl, encoded);
        }
        if (encoded > 0 && encoded <= (int)sizeof(pkt->data)) {
            pkt->len = (uint16_t)encoded;
            if (xQueueSend(tx_queue_, pkt, pdMS_TO_TICKS(10)) != pdTRUE) {
                /* Drop oldest frame to keep latency low. */
                OpusPacket discard;
                (void)xQueueReceive(tx_queue_, &discard, 0);
                (void)xQueueSend(tx_queue_, pkt, 0);
                stats_.tx_drops++;
            }
        }
    }
}

void XiaozhiClient::spkTaskLoop(void)
{
    enum { MAX_PCM_SAMPLES = 2880 }; /* Up to 120 ms @ 24 kHz */
    int16_t *pcm = new int16_t[MAX_PCM_SAMPLES];
    OpusPacket *pkt = new OpusPacket();
    OpusDecoderWrapper dec;

    if (pcm == nullptr || pkt == nullptr || !dec.begin(16000U, 1)) {
        Serial.println("[XZ-SPK] Opus decoder init failed!");
        delete[] pcm;
        delete pkt;
        for (;;) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    bool dac_unmuted = false;
    bool first_frame_logged = false;
    uint32_t seen_abort_seq = abort_seq_;
    uint32_t last_underruns = Audio.underrunCount();
    uint32_t spk_frames = 0U;
    for (;;) {
        uint32_t cur_abort = abort_seq_;
        if (cur_abort != seen_abort_seq) {
            seen_abort_seq = cur_abort;
            Audio.flush();
            Audio.setMuted(true);
            dec.reset();
            dac_unmuted = false;
            first_frame_logged = false;
            spk_frames = 0U;
            spk_busy_ = false;
        }

        if (xQueueReceive(rx_queue_, pkt, pdMS_TO_TICKS(30)) == pdTRUE) {
            cur_abort = abort_seq_;
            if (cur_abort != seen_abort_seq || pkt->len == 0U) {
                seen_abort_seq = cur_abort;
                Audio.flush();
                Audio.setMuted(true);
                dec.reset();
                dac_unmuted = false;
                first_frame_logged = false;
                spk_frames = 0U;
                spk_busy_ = false;
                continue;
            }

            spk_busy_ = true;

            if (!dac_unmuted) {
                /* Pre-buffer up to ~420 ms (7 frames total) to absorb full-duplex Wi-Fi jitter. */
                for (int w = 0; w < 55; w++) {
                    if (abort_seq_ != seen_abort_seq || tts_eof_ ||
                        uxQueueMessagesWaiting(rx_queue_) >= 6U) {
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
                if (abort_seq_ != seen_abort_seq) {
                    continue;
                }
            }

            uint32_t sr = target_dac_sr_;
            if (dec.sampleRate() != sr) {
                (void)dec.begin(sr, 1);
            }
            if (!Audio.isActive() || Audio.sampleRate() != sr) {
                (void)Audio.begin(sr, volume_);
                dac_unmuted = true;
            }

            int n = dec.decode(pkt->data, (int)pkt->len, pcm, MAX_PCM_SAMPLES);
            if (n > 0) {
                spk_frames++;
                if (!first_frame_logged) {
                    first_frame_logged = true;
                    Serial.printf("[XZ-SPK] first frame n=%d sr=%u len=%u q=%u\n",
                                  n, (unsigned)sr, (unsigned)pkt->len,
                                  (unsigned)uxQueueMessagesWaiting(rx_queue_));
                }
            }
            if (n > 0 && abort_seq_ == seen_abort_seq) {
                size_t pos = 0U;
                size_t total = (size_t)n;
                while (pos < total && abort_seq_ == seen_abort_seq) {
                    size_t chunk = total - pos;
                    if (chunk > 480U) {
                        chunk = 480U;
                    }
                    size_t w = Audio.write(pcm + pos, chunk, 500U);
                    if (w == 0U) {
                        break;
                    }
                    pos += w;
                }
                if (!dac_unmuted && abort_seq_ == seen_abort_seq) {
                    Audio.setVolume(volume_);
                    Audio.setMuted(false);
                    dac_unmuted = true;
                }
            }
        } else {
            if (tts_eof_ && uxQueueMessagesWaiting(rx_queue_) == 0U) {
                if (dac_unmuted) {
                    Audio.markEndOfStream();
                    uint32_t wait_start = millis();
                    while (Audio.buffered() > 0U &&
                           abort_seq_ == seen_abort_seq &&
                           (uint32_t)(millis() - wait_start) < 1200U) {
                        vTaskDelay(pdMS_TO_TICKS(10));
                    }
                    if (abort_seq_ == seen_abort_seq) {
                        vTaskDelay(pdMS_TO_TICKS(50));
                    }
                    Audio.setMuted(true);
                    dac_unmuted = false;
                    first_frame_logged = false;
                    uint32_t cur_underruns = Audio.underrunCount();
                    Serial.printf("[XZ-SPK] drain done, underruns=%u frames=%u\n",
                                  (unsigned)(cur_underruns - last_underruns),
                                  (unsigned)spk_frames);
                    last_underruns = cur_underruns;
                }
                spk_frames = 0U;
                dec.reset();
                spk_busy_ = false;
            }
        }
    }
}
