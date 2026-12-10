#ifndef AC79_SRC_XIAOZHI_CLIENT_H
#define AC79_SRC_XIAOZHI_CLIENT_H

#include <Arduino.h>
#include <AcousticEchoCanceller.h>
#include <WebSocketClient.h>
#include <OpusCodec.h>
#include <WakeWordEngine.h>

#include "FreeRTOS.h"
#include "queue.h"

enum XiaozhiState {
    XZ_IDLE = 0,
    XZ_CONNECTING = 1,
    XZ_LISTENING = 2,
    XZ_SPEAKING = 3,
};

enum XiaozhiListenMode {
    XZ_MODE_REALTIME = 0,
    XZ_MODE_AUTO = 1,
    XZ_MODE_MANUAL = 2,
};

struct XiaozhiStats {
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t tx_drops;
    uint32_t rx_drops;
    uint32_t ota_ok;
    uint32_t ws_connects;
    uint32_t mcp_calls;
};

/**
 * Full-featured Xiaozhi AI voice assistant client (xiaozhi-esp32 WebSocket v1).
 *
 * Threading model:
 *   - WebSocketClient is owned exclusively by the caller task (poll/connect/start/stop/abort)
 *     to guarantee zero mbedTLS concurrency hazards.
 *   - Dedicated FreeRTOS task xz_mic (32 KiB stack) captures 16 kHz PCM & encodes 60 ms Opus.
 *   - Dedicated FreeRTOS task xz_spk (32 KiB stack) decodes Opus & streams PCM to WL82 DAC.
 */
class XiaozhiClient {
public:
    XiaozhiClient() = default;
    ~XiaozhiClient() = default;

    bool begin(const char *client_id, const char *ota_url = nullptr);
    bool fetchOta(void);
    bool connect(void);
    void disconnect(void);

    void poll(void);

    bool startListening(bool play_chime = true);
    void stopListening(void);
    void abortSpeaking(const char *reason = "user_interrupt");
    void toggleTalk(void);

    void setListenMode(XiaozhiListenMode mode);
    XiaozhiListenMode cycleListenMode(void);
    XiaozhiListenMode listenMode(void) const { return listen_mode_; }
    const char *listenModeName(void) const;

    void setVolume(uint16_t volume);
    uint16_t volume(void) const { return volume_; }
    uint8_t volumePercent(void) const;
    void setVolumePercent(int percent);
    uint16_t cycleVolume(void);

    void setWakeWordEngine(WakeWordEngine *kws);
    void setWakeWordEnabled(bool enabled);
    void setWakeWordPaused(bool paused);
    void setWakeWordVerbose(bool verbose) { kws_verbose_ = verbose; }
    bool isWakeWordVerbose(void) const { return kws_verbose_; }
    bool isWakeWordArmed(void) const;

    XiaozhiState state(void) const { return state_; }
    const char *stateName(void) const;
    bool isConnected(void);
    bool needsActivation(void) const { return activation_code_[0] != '\0'; }
    const char *activationCode(void) const { return activation_code_; }
    const char *sessionId(void) const { return session_id_; }
    uint32_t serverSampleRate(void) const { return target_dac_sr_; }
    const XiaozhiStats &stats(void) const { return stats_; }

    void playChime(uint32_t freq1_hz, uint32_t freq2_hz = 0U, uint32_t dur_ms = 90U);

private:
    struct OpusPacket {
        uint16_t len;
        uint8_t data[512];
    };

    static void micTaskEntry(void *arg);
    static void spkTaskEntry(void *arg);
    void micTaskLoop(void);
    void spkTaskLoop(void);

    void handleTextMessage(const char *json, size_t len);
    void handleBinaryMessage(const uint8_t *data, size_t len);
    bool sendJson(const String &payload);

    char ota_url_[160] = {0};
    char mac_str_[24] = {0};
    char client_id_[40] = {0};
    char ws_url_[192] = {0};
    char ws_token_[192] = {0};
    char activation_code_[24] = {0};
    char activation_msg_[128] = {0};
    char session_id_[64] = {0};

    WebSocketClient ws_;
    volatile XiaozhiState state_ = XZ_IDLE;
    XiaozhiListenMode listen_mode_ = XZ_MODE_REALTIME;

    volatile bool initialized_ = false;
    volatile bool listening_ = false;
    volatile uint32_t abort_seq_ = 0U;
    volatile bool accept_rx_audio_ = false;
    volatile bool tts_eof_ = false;
    volatile bool auto_continued_ = false;
    volatile uint32_t speech_frames_ = 0U;
    volatile bool spk_busy_ = false;
    volatile uint32_t target_dac_sr_ = 16000U;
    volatile uint16_t volume_ = 12288U;

    WakeWordEngine *kws_ = nullptr;
    volatile bool kws_enabled_ = true;
    volatile bool kws_paused_ = false;
    volatile bool kws_verbose_ = false;
    volatile bool wake_triggered_ = false;

    QueueHandle_t tx_queue_ = nullptr;
    QueueHandle_t rx_queue_ = nullptr;

    uint32_t last_ws_activity_ms_ = 0U;
    uint32_t last_ota_retry_ms_ = 0U;
    uint8_t ws_rx_buf_[2048] = {0};
    XiaozhiStats stats_ = {0};
};

#endif /* AC79_SRC_XIAOZHI_CLIENT_H */
