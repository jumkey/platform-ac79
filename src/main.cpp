#include <Arduino.h>
#include <ArduinoJson.h>
#include <AcousticEchoCanceller.h>
#include <LittleFS.h>
#include <OpusCodec.h>
#include <WakeWordEngine.h>
#include <WiFiManager.h>
#include "XiaozhiClient.h"
#include "ac79_copex.h"
#include "audio_codec.h"
#include "board.h"
#include "board_xiaodu.h"
#include "mbedtls_port.h"

#include <cmath>
#include <cstdio>

#ifndef WIFI_TEST_SSID
#define WIFI_TEST_SSID ""
#endif

#ifndef WIFI_TEST_PWD
#define WIFI_TEST_PWD ""
#endif

static uint32_t s_boot_cnt = 0U;
static char s_client_id[40] = {0};
static uint16_t s_saved_volume = 12288U;
static uint8_t s_saved_mode = (uint8_t)XZ_MODE_REALTIME;
static uint16_t s_seen_volume = 12288U;
static uint8_t s_seen_mode = (uint8_t)XZ_MODE_REALTIME;
static uint32_t s_settings_dirty_ms = 0U;
static uint32_t s_last_batt_check_ms = 0U;
static uint32_t s_last_low_batt_warn_ms = 0U;
static XiaozhiClient s_xiaozhi;
static WakeWordEngine s_kws;
static WiFiManager s_wm;
static uint32_t s_last_hb_ms = 0U;
extern void run_llvm23_hw_verify(void);

static void generate_uuid_v4(char *out, size_t cap)
{
    uint8_t r[16];
    ac79_random_bytes(r, sizeof(r));
    r[6] = (uint8_t)((r[6] & 0x0fU) | 0x40U);
    r[8] = (uint8_t)((r[8] & 0x3fU) | 0x80U);
    snprintf(out, cap,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7],
             r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
}

static void init_nvs_identity(void)
{
    Preferences prefs;
    if (!prefs.begin("xiaozhi", false)) {
        Serial.println("[NVS] Preferences.begin failed");
        generate_uuid_v4(s_client_id, sizeof(s_client_id));
        return;
    }

    uint32_t cnt = prefs.getUInt("boot_cnt", 0U) + 1U;
    prefs.putUInt("boot_cnt", cnt);

    String cid = prefs.getString("client_id", "");
    if (cid.length() != 36U) {
        char gen[40];
        generate_uuid_v4(gen, sizeof(gen));
        prefs.putString("client_id", gen);
    }

    s_boot_cnt = prefs.getUInt("boot_cnt", 0U);
    prefs.getString("client_id", s_client_id, sizeof(s_client_id));

    uint32_t vol = prefs.getUInt("volume", 12288U);
    if (vol > 16384U) {
        vol = 12288U;
    }
    uint32_t mode = prefs.getUInt("listen_mode", (uint32_t)XZ_MODE_REALTIME);
    if (mode > (uint32_t)XZ_MODE_MANUAL) {
        mode = (uint32_t)XZ_MODE_REALTIME;
    }
    s_saved_volume = (uint16_t)vol;
    s_saved_mode = (uint8_t)mode;
    s_seen_volume = s_saved_volume;
    s_seen_mode = s_saved_mode;
    prefs.end();

    Serial.printf("[NVS] boot_cnt=%u client_id=%s vol=%u mode=%u\n",
                  (unsigned)s_boot_cnt, s_client_id,
                  (unsigned)s_saved_volume, (unsigned)s_saved_mode);
}

static void persist_settings_if_needed(bool force)
{
    uint16_t cur_vol = s_xiaozhi.volume();
    uint8_t cur_mode = (uint8_t)s_xiaozhi.listenMode();
    uint32_t now_ms = millis();

    if (cur_vol != s_seen_volume || cur_mode != s_seen_mode) {
        s_seen_volume = cur_vol;
        s_seen_mode = cur_mode;
        s_settings_dirty_ms = now_ms;
    }
    if (cur_vol == s_saved_volume && cur_mode == s_saved_mode) {
        return;
    }
    if (!force) {
        if ((uint32_t)(now_ms - s_settings_dirty_ms) < 1500U) {
            return;
        }
        /* Defer Flash sector erase while TTS is actively streaming to avoid audio glitch. */
        if (s_xiaozhi.state() == XZ_SPEAKING) {
            return;
        }
    }

    Preferences prefs;
    if (!prefs.begin("xiaozhi", false)) {
        return;
    }
    if (cur_vol != s_saved_volume) {
        prefs.putUInt("volume", (uint32_t)cur_vol);
    }
    if (cur_mode != s_saved_mode) {
        prefs.putUInt("listen_mode", (uint32_t)cur_mode);
    }
    prefs.end();
    s_saved_volume = cur_vol;
    s_saved_mode = cur_mode;
    Serial.printf("[NVS] Saved settings: vol=%u(%u%%) mode=%s\n",
                  (unsigned)s_saved_volume,
                  (unsigned)s_xiaozhi.volumePercent(),
                  s_xiaozhi.listenModeName());
}

static void play_volume_chime(uint16_t vol)
{
    uint32_t freq = 1318U;
    if (vol <= 4096U) {
        freq = 660U;
    } else if (vol <= 8192U) {
        freq = 880U;
    } else if (vol <= 12288U) {
        freq = 1046U;
    }
    s_xiaozhi.playChime(freq, 0U, 85U);
}

static void play_mode_chime(XiaozhiListenMode mode)
{
    switch (mode) {
    case XZ_MODE_REALTIME:
        s_xiaozhi.playChime(880U, 1320U, 85U);
        break;
    case XZ_MODE_AUTO:
        s_xiaozhi.playChime(880U, 880U, 85U);
        break;
    case XZ_MODE_MANUAL:
    default:
        s_xiaozhi.playChime(660U, 0U, 95U);
        break;
    }
}

static void check_low_battery(uint32_t now_ms)
{
    if ((uint32_t)(now_ms - s_last_batt_check_ms) < 30000U) {
        return;
    }
    s_last_batt_check_ms = now_ms;
    if (s_xiaozhi.state() != XZ_IDLE || Power.isCharging()) {
        return;
    }
    uint8_t pct = Power.batteryPercent();
    if (pct > 15U) {
        return;
    }
    if (s_last_low_batt_warn_ms == 0U || (uint32_t)(now_ms - s_last_low_batt_warn_ms) >= 300000U) {
        s_last_low_batt_warn_ms = now_ms;
        Serial.printf("[PWR] Low battery warning: %umV (%u%%)\n",
                      (unsigned)Power.batteryMillivolts(), (unsigned)pct);
        s_xiaozhi.playChime(440U, 440U, 80U);
    }
}

static void run_opus_benchmark(void)
{
    OpusBenchmarkResult r = opusRunSelfTest();
    Serial.printf("[OPUS] ok=%d enc=%dB(%ums) dec=%d(%ums) peak=%d state=(enc=%uB dec=%uB)\n",
                  r.ok ? 1 : 0,
                  r.encoded_bytes, (unsigned)r.encode_ms,
                  r.decoded_samples, (unsigned)r.decode_ms,
                  (int)r.peak_pcm,
                  (unsigned)r.enc_state_bytes,
                  (unsigned)r.dec_state_bytes);
}

static void run_littlefs_self_test(void)
{
    if (!LittleFS.begin(true)) {
        Serial.println("[FS] LittleFS.begin failed");
        return;
    }
    File wf = LittleFS.open("/boot.txt", FILE_WRITE);
    if (wf) {
        wf.printf("boot=%u", (unsigned)s_boot_cnt);
        wf.close();
    }
    File rf = LittleFS.open("/boot.txt", FILE_READ);
    char buf[32] = {0};
    if (rf) {
        rf.read(reinterpret_cast<uint8_t *>(buf), sizeof(buf) - 1U);
        rf.close();
    }
    Serial.printf("[FS] LittleFS OK: content='%s' used=%u/%u\n",
                  buf, (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
}

static void run_sntp_sync(void)
{
    if (!WiFi.isConnected()) {
        Serial.println("[SNTP] skipped (Wi-Fi disconnected)");
        return;
    }
    if (configTime(8 * 3600, 0, "ntp.aliyun.com", "pool.ntp.org")) {
        struct ac79_tm tm_now;
        if (getLocalTime(&tm_now, 0U)) {
            Serial.printf("[SNTP] %04d-%02d-%02d %02d:%02d:%02d CST (epoch=%u)\n",
                          tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                          tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec,
                          (unsigned)sntpEpochUTC());
        }
    } else {
        Serial.println("[SNTP] sync failed");
    }
}

static void print_status(void)
{
    uint16_t vbat_raw = 0U;
    uint16_t key_raw = 0U;
    uint32_t vbat_mv = Power.batteryMillivolts(&vbat_raw);
    ButtonId key = Button.current(&key_raw);
    const XiaozhiStats &st = s_xiaozhi.stats();

    Serial.printf("[STATUS] vbat=%umV(%u%%) chg=%d key=%s(%u) free=%u xz=%s ws=%d mode=%s sr=%u vol=%u(%u%%) kws=%u mcp=%u tx=%u rx=%u",
                  (unsigned)vbat_mv,
                  (unsigned)Power.batteryPercent(),
                  Power.isCharging() ? 1 : 0,
                  Button.name(key), (unsigned)key_raw,
                  (unsigned)Power.freeHeap(),
                  s_xiaozhi.stateName(),
                  s_xiaozhi.isConnected() ? 1 : 0,
                  s_xiaozhi.listenModeName(),
                  (unsigned)s_xiaozhi.serverSampleRate(),
                  (unsigned)s_xiaozhi.volume(),
                  (unsigned)s_xiaozhi.volumePercent(),
                  (unsigned)s_kws.dtw().templateCount(),
                  (unsigned)st.mcp_calls,
                  (unsigned)st.tx_frames,
                  (unsigned)st.rx_frames);
    if (WiFi.isConnected()) {
        Serial.print(" ip=");
        Serial.print(WiFi.localIP());
        Serial.printf(" rssi=%d", (int)WiFi.RSSI());
    }
    if (s_xiaozhi.needsActivation()) {
        Serial.printf(" act=%s", s_xiaozhi.activationCode());
    }
    Serial.println();
}

static void print_audio_diag(void)
{
    struct audio_diag_info d;
    audio_get_diag(&d);
    Serial.printf("[DIAG] DAC(con=0x%08x vl0=0x%08x hrp=%u swp=%u irqs=%u und=%u buf=%u) ADC(con=0x%08x hwp=%u srp=%u irqs=%u smp=%u)\n",
                  (unsigned)d.dac_con, (unsigned)d.dac_vl0, (unsigned)d.dac_hrp, (unsigned)d.dac_swp,
                  (unsigned)d.dac_irqs, (unsigned)d.dac_underruns, (unsigned)d.dac_buf,
                  (unsigned)d.adc_con, (unsigned)d.adc_hwp, (unsigned)d.adc_srp,
                  (unsigned)d.adc_irqs, (unsigned)d.adc_samples);
    Serial.printf("[DIAG] PA4(out=%u dir=%u in=%u mute_lvl=%d) DAA(%08x %08x %08x %08x) ADA(%08x %08x %08x)\n",
                  (unsigned)d.pa4_out, (unsigned)d.pa4_dir, (unsigned)d.pa4_in, board_pa_mute_level(),
                  (unsigned)d.daa_con0, (unsigned)d.daa_con1, (unsigned)d.daa_con2, (unsigned)d.daa_con3,
                  (unsigned)d.ada_con0, (unsigned)d.ada_con1, (unsigned)d.ada_con2);
    Serial.printf("[DIAG] even(dc=%d pk=%d) odd(dc=%d pk=%d) raw=[",
                  (int)d.even_dc, (int)d.even_peak, (int)d.odd_dc, (int)d.odd_peak);
    for (int i = 0; i < 16; i++) {
        Serial.printf("%s%d", (i > 0) ? "," : "", (int)d.adc_raw[i]);
    }
    Serial.println("]");
}

static void run_mic_loopback_test(void)
{
    if (s_xiaozhi.state() != XZ_IDLE) {
        s_xiaozhi.abortSpeaking("local_loopback");
    }
    s_xiaozhi.setWakeWordPaused(true);

    enum { LOOPBACK_SAMPLES = 24000 };
    int16_t *rec = new int16_t[LOOPBACK_SAMPLES];
    if (rec == nullptr) {
        Serial.println("[TEST] new int16_t[] failed");
        return;
    }

    if (!Mic.begin(16000U)) {
        Serial.println("[TEST] Mic.begin failed");
        delete[] rec;
        return;
    }

    Mic.flush();
    Serial.println("[TEST] Recording 1.5s from MIC1 (PH8/PH9)...");
    size_t got = Mic.record(rec, LOOPBACK_SAMPLES, 100U);
    uint32_t adc_irqs = Mic.irqCount();

    int32_t peak = 0;
    size_t peak_idx = 0U;
    uint32_t clips = 0U;
    int first_clip = -1;
    int last_clip = -1;
    for (size_t i = 0U; i < got; i++) {
        int32_t mag = (rec[i] < 0) ? -(int32_t)rec[i] : (int32_t)rec[i];
        if (mag > peak) {
            peak = mag;
            peak_idx = i;
        }
        if (mag >= 30000) {
            clips++;
            if (first_clip < 0) {
                first_clip = (int)i;
            }
            last_clip = (int)i;
        }
    }
    Serial.printf("[TEST] Recorded samples=%u irqs=%u peak=%d clips=%u\n",
                  (unsigned)got, (unsigned)adc_irqs, (int)peak, (unsigned)clips);
    if (peak > 4000 && got >= 24U) {
        size_t s0 = (peak_idx >= 6U) ? (peak_idx - 6U) : 0U;
        if (s0 > got - 24U) {
            s0 = got - 24U;
        }
        Serial.printf("[TEST-SPIKE] pk=%d idx=%u(%%160=%u) clips=%u span=[%d..%d] raw[%u..%u]=[%d",
                      (int)peak, (unsigned)peak_idx, (unsigned)(peak_idx % 160U),
                      (unsigned)clips, first_clip, last_clip,
                      (unsigned)s0, (unsigned)(s0 + 23U), (int)rec[s0]);
        for (size_t k = 1U; k < 24U; k++) {
            Serial.printf(",%d", (int)rec[s0 + k]);
        }
        Serial.println("]");
    }

    Mic.end();
    if (got > 0U && Audio.begin(16000U, s_xiaozhi.volume())) {
        size_t pos = 0U;
        while (pos < got) {
            size_t chunk = got - pos;
            if (chunk > 480U) {
                chunk = 480U;
            }
            if (Audio.write(rec + pos, chunk, 500U) == 0U) {
                break;
            }
            pos += chunk;
        }
        Audio.markEndOfStream();
        uint32_t wstart = millis();
        while (Audio.buffered() > 0U && (uint32_t)(millis() - wstart) < 1000U) {
            delay(10);
        }
        delay(50);
        print_audio_diag();
        Audio.setMuted(true);
    } else {
        print_audio_diag();
    }

    delete[] rec;
    s_xiaozhi.setWakeWordPaused(false);
    Serial.println("[TEST] Mic loopback done");
}

static void run_tone_silence_test(void)
{
    if (s_xiaozhi.state() != XZ_IDLE) {
        s_xiaozhi.abortSpeaking("local_tone_test");
    }
    if (!Audio.begin(24000U, s_xiaozhi.volume())) {
        Serial.println("[TEST] Audio.begin(24000) failed");
        return;
    }
    Serial.println("[TEST] Playing 500ms 440Hz @9000 + 250ms silence + 500ms 440Hz @30000 @ 24kHz...");
    Audio.playTone(440U, 500U, 9000);

    int16_t zeros[480] = { 0 };
    for (int i = 0; i < 12; i++) { /* ~240 ms silence */
        (void)Audio.write(zeros, 480U, 500U);
    }
    Audio.playTone(440U, 500U, 30000);

    for (int i = 0; i < 20; i++) { /* ~400 ms trailing silence */
        (void)Audio.write(zeros, 480U, 500U);
    }
    Audio.markEndOfStream();
    uint32_t wstart = millis();
    while (Audio.buffered() > 0U && (uint32_t)(millis() - wstart) < 1000U) {
        delay(10);
    }
    delay(50);
    print_audio_diag();
    Audio.setMuted(true);
    Serial.println("[TEST] Tone+silence done");
}

static void dump_aec_pcm_base64(const int16_t *interleaved, size_t total_samples)
{
    static const char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(interleaved);
    size_t total_bytes = total_samples * 3U * sizeof(int16_t);

    /* Standard IEEE CRC32 for transfer integrity verification. */
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0U; i < total_bytes; i++) {
        crc ^= bytes[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
        }
    }
    crc ^= 0xFFFFFFFFU;

    Serial.printf("[AEC-DUMP-BEGIN] sr=16000 ch=3 samples=%u bytes=%u crc32=%08x\n",
                  (unsigned)total_samples, (unsigned)total_bytes, (unsigned)crc);
    delay(5);

    char line[80];
    size_t pos = 0U;
    uint32_t lines = 0U;
    while (pos < total_bytes) {
        size_t chunk = total_bytes - pos;
        if (chunk > 48U) {
            chunk = 48U;
        }
        size_t o = 0U;
        for (size_t i = 0U; i < chunk; i += 3U) {
            uint32_t b0 = bytes[pos + i];
            uint32_t b1 = (i + 1U < chunk) ? bytes[pos + i + 1U] : 0U;
            uint32_t b2 = (i + 2U < chunk) ? bytes[pos + i + 2U] : 0U;
            uint32_t v = (b0 << 16) | (b1 << 8) | b2;
            line[o++] = kB64[(v >> 18) & 0x3FU];
            line[o++] = kB64[(v >> 12) & 0x3FU];
            line[o++] = (i + 1U < chunk) ? kB64[(v >> 6) & 0x3FU] : '=';
            line[o++] = (i + 2U < chunk) ? kB64[v & 0x3FU] : '=';
        }
        line[o] = '\0';
        Serial.print("[AEC-DUMP] ");
        Serial.println(line);
        pos += chunk;
        lines++;
        /* Pace to ~25 KB/s so the 16 KiB non-blocking USB CDC TX ring never overflows. */
        if ((lines & 1U) == 0U) {
            delay(6);
        }
    }
    delay(40);
    Serial.printf("[AEC-DUMP-END] samples=%u crc32=%08x\n",
                  (unsigned)total_samples, (unsigned)crc);
}

static void run_aec_loopback_test(bool dump_audio)
{
    if (s_xiaozhi.state() != XZ_IDLE) {
        s_xiaozhi.abortSpeaking("local_aec_test");
    }
    s_xiaozhi.setWakeWordPaused(true);
    uint16_t test_vol = 16384U;
    if (!Audio.begin(16000U, test_vol)) {
        Serial.println("[AEC] Audio.begin(16000) failed");
        s_xiaozhi.setWakeWordPaused(false);
        return;
    }
    if (!Mic.beginWithRef(16000U)) {
        Serial.println("[AEC] Mic.beginWithRef(16000) failed");
        Audio.setMuted(true);
        s_xiaozhi.setWakeWordPaused(false);
        return;
    }
    Audio.setMuted(false);

    AcousticEchoCanceller aec;
    if (!aec.begin(256U, true)) {
        Serial.println("[AEC] AcousticEchoCanceller::begin failed");
        Mic.end();
        Audio.setMuted(true);
        s_xiaozhi.setWakeWordPaused(false);
        return;
    }

    enum { FRAME_SAMPLES = 320, TOTAL_FRAMES = 80, TOTAL_SAMPLES = FRAME_SAMPLES * TOTAL_FRAMES };
    int16_t tx[FRAME_SAMPLES];
    int16_t mic[FRAME_SAMPLES];
    int16_t ref[FRAME_SAMPLES];
    int16_t out[FRAME_SAMPLES];

    int16_t *cap = nullptr;
    size_t cap_samples = 0U;
    if (dump_audio) {
        cap = new int16_t[TOTAL_SAMPLES * 3U];
        if (cap == nullptr) {
            Serial.println("[AEC] OOM allocating 153KB capture buffer");
            aec.end();
            Mic.end();
            Audio.setMuted(true);
            s_xiaozhi.setWakeWordPaused(false);
            return;
        }
    }

    /* Pre-fill 2 frames (40 ms) of 800Hz tone, then 10 frames 800Hz + 70 frames wideband noise. */
    uint32_t lfsr = 0x13579BDFU;
    int32_t lp = 0;
    uint32_t tone_idx = 0U;
    auto fill_excitation = [&](int16_t *dst, bool use_tone) {
        if (use_tone) {
            for (size_t i = 0U; i < FRAME_SAMPLES; i++) {
                /* 800 Hz @ 16 kHz = 20 samples/period, amplitude 20000 */
                float ph = (float)(tone_idx % 20U) * (6.2831853f / 20.0f);
                dst[i] = (int16_t)(ac79_fast_sinf(ph) * 20000.0f);
                tone_idx++;
            }
            return;
        }
        for (size_t i = 0U; i < FRAME_SAMPLES; i++) {
            lfsr ^= lfsr << 13;
            lfsr ^= lfsr >> 17;
            lfsr ^= lfsr << 5;
            int32_t w = (int32_t)(int16_t)(lfsr & 0xFFFFU);
            /* 1-pole low-pass for speech-like spectral tilt (~2.5 kHz). */
            lp = (lp * 3 + w) >> 2;
            dst[i] = (int16_t)lp;
        }
    };

    Serial.printf("[AEC] Playing 0.2s 800Hz + 1.4s wideband (vol=%u) + capturing MIC1 & AUX3...\n",
                  (unsigned)test_vol);
    Mic.flush();
    for (int p = 0; p < 2; p++) {
        fill_excitation(tx, true);
        (void)Audio.write(tx, FRAME_SAMPLES, 100U);
    }

    for (int f = 0; f < TOTAL_FRAMES; f++) {
        fill_excitation(tx, f < 10);
        (void)Audio.write(tx, FRAME_SAMPLES, 40U);

        size_t got = Mic.readWithRef(mic, ref, FRAME_SAMPLES, 100U);
        if (got > 0U) {
            aec.process(mic, ref, out, got);
            if (cap != nullptr) {
                for (size_t i = 0U; i < got && cap_samples < TOTAL_SAMPLES; i++) {
                    size_t base = cap_samples * 3U;
                    cap[base + 0U] = mic[i];
                    cap[base + 1U] = ref[i];
                    cap[base + 2U] = out[i];
                    cap_samples++;
                }
            }
        }
        if (((f + 1) % 10) == 0) {
            const AecStats &st = aec.stats();
            Serial.printf("[AEC] t=%4ums mic_rms=%5u ref_rms=%5u out_rms=%5u ERLE=%3ddB clips=%u dt=%u\n",
                          (unsigned)((f + 1) * 20),
                          (unsigned)st.mic_rms,
                          (unsigned)st.ref_rms,
                          (unsigned)st.out_rms,
                          (int)st.erle_db,
                          (unsigned)st.ref_clips,
                          (unsigned)st.double_talk_frames);
        }
    }

    Audio.markEndOfStream();
    delay(80);
    print_audio_diag();
    Audio.setMuted(true);
    Mic.end();
    aec.end();

    if (cap != nullptr) {
        dump_aec_pcm_base64(cap, cap_samples);
        delete[] cap;
    }

    s_xiaozhi.setWakeWordPaused(false);
    Serial.println("[AEC] Loopback probe done");
}

static void init_kws_from_littlefs(void)
{
    s_kws.begin();
    if (!LittleFS.begin(true)) {
        Serial.println("[KWS] LittleFS.begin failed; wake word templates not loaded");
        return;
    }
    uint8_t *blob = new uint8_t[4096];
    if (blob == nullptr) {
        return;
    }
    size_t loaded = 0U;
    for (size_t i = 0U; i < DtwKwsBackend::kMaxTemplates; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/kws/tpl_%u.kws", (unsigned)i);
        File f = LittleFS.open(path, FILE_READ);
        if (!f) {
            continue;
        }
        size_t n = f.read(blob, 4096U);
        f.close();
        if (n > 0U && s_kws.dtw().deserializeAndAddTemplate(blob, n)) {
            loaded++;
        }
    }
    delete[] blob;
    Serial.printf("[KWS] Ready (%s): %u/%u templates loaded (thr=%d)\n",
                  s_kws.backendName(),
                  (unsigned)loaded,
                  (unsigned)DtwKwsBackend::kMaxTemplates,
                  (int)s_kws.dtw().threshold());
}

static void run_kws_enroll(void)
{
    if (s_kws.dtw().templateCount() >= DtwKwsBackend::kMaxTemplates) {
        Serial.println("[KWS] Template slots full (4/4). Send 'x' to clear first.");
        return;
    }
    if (s_xiaozhi.state() != XZ_IDLE) {
        s_xiaozhi.abortSpeaking("kws_enroll");
    }
    s_xiaozhi.setWakeWordPaused(true);

    enum { ENROLL_SAMPLES = 32000 }; /* 2.0 s @ 16 kHz */
    int16_t *rec = new int16_t[ENROLL_SAMPLES];
    if (rec == nullptr) {
        Serial.println("[KWS] OOM allocating enroll buffer");
        s_xiaozhi.setWakeWordPaused(false);
        return;
    }

    s_xiaozhi.playChime(1046U, 0U, 120U);
    delay(40);
    if (!Mic.begin(16000U)) {
        Serial.println("[KWS] Mic.begin failed");
        delete[] rec;
        s_xiaozhi.setWakeWordPaused(false);
        return;
    }
    Mic.flush();
    Serial.println("[KWS] Speak wake word now (recording 2.0s)...");
    size_t got = Mic.record(rec, ENROLL_SAMPLES, 100U);
    Mic.end();

    /* Apply the same 220 Hz DF2T Butterworth HPF used during inference (rejects 50 Hz hum). */
    AecHpf220 hpf;
    hpf.process(rec, got);

    int frames = 0;
    size_t idx = s_kws.dtw().templateCount();
    if (!s_kws.dtw().enrollFromPcm(rec, got, &frames)) {
        Serial.println("[KWS] Enroll failed (too quiet or too short). Try speaking closer.");
        delete[] rec;
        s_xiaozhi.setWakeWordPaused(false);
        return;
    }
    delete[] rec;

    size_t saved_bytes = 0U;
    if (LittleFS.begin(true)) {
        LittleFS.mkdir("/kws");
        uint8_t *blob = new uint8_t[4096];
        if (blob != nullptr) {
            size_t blen = s_kws.dtw().serializeTemplate(idx, blob, 4096U);
            if (blen > 0U) {
                char path[32];
                snprintf(path, sizeof(path), "/kws/tpl_%u.kws", (unsigned)idx);
                File f = LittleFS.open(path, FILE_WRITE);
                if (f) {
                    saved_bytes = f.write(blob, blen);
                    f.close();
                }
            }
            delete[] blob;
        }
    }
    s_xiaozhi.setWakeWordPaused(false);
    s_xiaozhi.playChime(1320U, 1568U, 60U);
    Serial.printf("[KWS] Enrolled tpl #%u (frames=%d saved=%uB total=%u/%u). Offline wake ARMED!\n",
                  (unsigned)idx, frames, (unsigned)saved_bytes,
                  (unsigned)s_kws.dtw().templateCount(),
                  (unsigned)DtwKwsBackend::kMaxTemplates);
}

static void clear_kws_templates(void)
{
    s_xiaozhi.setWakeWordPaused(true);
    s_kws.dtw().clearTemplates();
    if (LittleFS.begin(true)) {
        for (size_t i = 0U; i < DtwKwsBackend::kMaxTemplates; i++) {
            char path[32];
            snprintf(path, sizeof(path), "/kws/tpl_%u.kws", (unsigned)i);
            LittleFS.remove(path);
        }
    }
    s_xiaozhi.setWakeWordPaused(false);
    Serial.println("[KWS] Cleared all wake-word templates (DISARMED)");
}

static void run_ble_test(void)
{
    if (!BLE.isActive()) {
        Serial.println("[BLE] Starting WL82 btctrler + open-source HCI BLE Host...");
        if (!BLE.begin("AC79-Xiaodu")) {
            Serial.println("[BLE] BLE.begin failed");
            return;
        }
    }
    Serial.printf("[BLE] BD_ADDR=%s\n", BLE.macAddress().c_str());
    if (BLE.startAdvertising("AC79-Xiaodu")) {
        Serial.println("[BLE] Advertising as 'AC79-Xiaodu'");
    }
    Serial.println("[BLE] Scanning nearby BLE devices for 3s...");
    int n = BLE.scan(3000U);
    Serial.printf("[BLE] Found %d devices:\n", n);
    for (int i = 0; i < n; i++) {
        const BleScanDevice *d = BLE.scanDevice((size_t)i);
        if (d != nullptr) {
            Serial.printf("  [%d] %02X:%02X:%02X:%02X:%02X:%02X rssi=%d name='%s'\n",
                          i, d->addr[5], d->addr[4], d->addr[3],
                          d->addr[2], d->addr[1], d->addr[0],
                          (int)d->rssi, d->name);
        }
    }
}

typedef uint64_t (*copex_fn_t)(uint32_t lo, uint32_t hi);

#if !defined(__x86_64__) && !defined(__aarch64__) && !defined(__arm__)
#define DEFINE_COPEX_FN(M) \
static __attribute__((noinline)) uint64_t copex_m##M(uint32_t lo, uint32_t hi) { \
    register uint32_t r0 __asm__("r0") = lo; \
    register uint32_t r1 __asm__("r1") = hi; \
    __asm__ volatile (".short 0xe1ff, " #M "\n\t" : "+r"(r0), "+r"(r1) :: "memory"); \
    return ((uint64_t)r1 << 32) | (uint64_t)r0; \
}
#else
#define DEFINE_COPEX_FN(M) \
static __attribute__((noinline)) uint64_t copex_m##M(uint32_t lo, uint32_t hi) { \
    return ((uint64_t)hi << 32) | (uint64_t)lo; \
}
#endif

DEFINE_COPEX_FN(0)  DEFINE_COPEX_FN(1)  DEFINE_COPEX_FN(2)  DEFINE_COPEX_FN(3)
DEFINE_COPEX_FN(4)  DEFINE_COPEX_FN(5)  DEFINE_COPEX_FN(6)  DEFINE_COPEX_FN(7)
DEFINE_COPEX_FN(8)  DEFINE_COPEX_FN(9)  DEFINE_COPEX_FN(10) DEFINE_COPEX_FN(11)
DEFINE_COPEX_FN(12) DEFINE_COPEX_FN(13) DEFINE_COPEX_FN(14) DEFINE_COPEX_FN(15)
DEFINE_COPEX_FN(16) DEFINE_COPEX_FN(17) DEFINE_COPEX_FN(18) DEFINE_COPEX_FN(19)
DEFINE_COPEX_FN(20) DEFINE_COPEX_FN(21) DEFINE_COPEX_FN(22) DEFINE_COPEX_FN(23)
DEFINE_COPEX_FN(24) DEFINE_COPEX_FN(25) DEFINE_COPEX_FN(26) DEFINE_COPEX_FN(27)
DEFINE_COPEX_FN(28) DEFINE_COPEX_FN(29) DEFINE_COPEX_FN(30) DEFINE_COPEX_FN(31)

static const copex_fn_t kCopexFns[32] = {
    copex_m0,  copex_m1,  copex_m2,  copex_m3,  copex_m4,  copex_m5,  copex_m6,  copex_m7,
    copex_m8,  copex_m9,  copex_m10, copex_m11, copex_m12, copex_m13, copex_m14, copex_m15,
    copex_m16, copex_m17, copex_m18, copex_m19, copex_m20, copex_m21, copex_m22, copex_m23,
    copex_m24, copex_m25, copex_m26, copex_m27, copex_m28, copex_m29, copex_m30, copex_m31,
};

static void run_copex_probe(void)
{
    static const uint32_t kVecLo[5] = {
        0x00000000U, /* V0: zero */
        0x01000000U, /* V1: Q24(1.0) -> exp(1) */
        0x00C00000U, /* V2: Q23(1.5) -> ln(1.5) */
        0x10000000U, /* V3: Q29(0.5) */
        0x3F800000U, /* V4: IEEE-754 1.0f */
    };
    static const uint32_t kVecHi[5] = {
        0x00000000U, /* V0: 0 */
        0x00000001U, /* V1: 1 */
        0x00000001U, /* V2: 1 */
        0x08000000U, /* V3: Q29(0.25) */
        0x3F000000U, /* V4: IEEE-754 0.5f */
    };

    Serial.println("[COPEX] Probing modes 0..31 (encoding ff e1 <m> 00, r1_r0 = copex(r1_r0) (m)):");
    Serial.println("[COPEX] V0=(0,0) V1=(01000000,1) V2=(00C00000,1) V3=(10000000,08000000) V4=(3F800000,3F000000)");
    for (int m = 0; m < 32; m++) {
        Serial.printf("[COPEX] m=%2d", m);
        for (int v = 0; v < 5; v++) {
            uint64_t r = kCopexFns[m](kVecLo[v], kVecHi[v]);
            uint32_t olo = (uint32_t)(r & 0xFFFFFFFFU);
            uint32_t ohi = (uint32_t)(r >> 32);
            Serial.printf(" V%d=%08x/%08x", v, (unsigned)olo, (unsigned)ohi);
        }
        Serial.println();
    }

    /* Mode 15 in-range determinism check (Q24(1.0) after m14 vs after m15) + out-of-range check */
    (void)copex_m14(0x10000000U, 0x08000000U);
    uint64_t e1_a = copex_m15(0x01000000U, 0U);
    uint64_t e1_b = copex_m15(0x01000000U, 0U);
    uint64_t e16_a = copex_m15(0x10000000U, 0x08000000U);
    uint64_t e16_b = copex_m15(0x10000000U, 0x08000000U);
    uint64_t ln15 = copex_m23(0x00C00000U, 1U);
    Serial.printf("[COPEX] m15(Q24 1.0): a=%08x/%08x b=%08x/%08x (same=%d)\n",
                  (unsigned)(e1_a & 0xFFFFFFFFU), (unsigned)(e1_a >> 32),
                  (unsigned)(e1_b & 0xFFFFFFFFU), (unsigned)(e1_b >> 32),
                  (e1_a == e1_b) ? 1 : 0);
    Serial.printf("[COPEX] m15(OOR 16.0): a=%08x/%08x b=%08x/%08x (same=%d)\n",
                  (unsigned)(e16_a & 0xFFFFFFFFU), (unsigned)(e16_a >> 32),
                  (unsigned)(e16_b & 0xFFFFFFFFU), (unsigned)(e16_b >> 32),
                  (e16_a == e16_b) ? 1 : 0);
    Serial.printf("[COPEX] m23(Q23 1.5): lo=0x%08x (Q24=%.6f, expect ln(1.5)=0.405465) hi=0x%08x\n",
                  (unsigned)(ln15 & 0xFFFFFFFFU),
                  (double)((int32_t)(ln15 & 0xFFFFFFFFU)) / 16777216.0,
                  (unsigned)(ln15 >> 32));

    /* IEEE-754 edge-case suite for LLVM / QEMU verification */
    struct EdgeCase {
        const char *tag;
        uint8_t mode;
        uint32_t lo;
        uint32_t hi;
    };
    static const EdgeCase kEdges[] = {
        /* Signed zero & subnormal */
        { "add(-0,+0)",     11, 0x80000000U, 0x00000000U },
        { "add(-0,-0)",     11, 0x80000000U, 0x80000000U },
        { "add(sub,1)",     11, 0x00000001U, 0x3F800000U },
        { "add(sub,sub)",   11, 0x00000001U, 0x00000001U },
        { "add(Inf,-Inf)",  11, 0x7F800000U, 0xFF800000U },
        { "add(qNaN,1)",    11, 0x7FC00000U, 0x3F800000U },
        { "sub(+0,-0)",     12, 0x80000000U, 0x00000000U },
        { "sub(Inf,Inf)",   12, 0x7F800000U, 0x7F800000U },
        /* fptosi rounding & overflow (m13) */
        { "f2i(+1.5)",      13, 0x3FC00000U, 0U },
        { "f2i(+2.5)",      13, 0x40200000U, 0U },
        { "f2i(-1.5)",      13, 0xBFC00000U, 0U },
        { "f2i(-1.7)",      13, 0xBFD9999AU, 0U },
        { "f2i(-2.5)",      13, 0xC0200000U, 0U },
        { "f2i(+1e20)",     13, 0x60AD78ECU, 0U },
        { "f2i(-1e20)",     13, 0xE0AD78ECU, 0U },
        { "f2i(qNaN)",      13, 0x7FC00000U, 0U },
        /* sitofp edge & rounding tie (m14) */
        { "i2f(INT_MIN)",   14, 0x80000000U, 0U },
        { "i2f(INT_MAX)",   14, 0x7FFFFFFFU, 0U },
        { "i2f(-1)",        14, 0xFFFFFFFFU, 0U },
        { "i2f(2^24+1)",    14, 0x01000001U, 0U },
        /* mul / div / ln / sqrt / exp special values */
        { "mul(Inf,0)",     25, 0x7F800000U, 0x00000000U },
        { "mul(qNaN,1)",    25, 0x7FC00000U, 0x3F800000U },
        { "mul(sub,2)",     25, 0x00000001U, 0x40000000U },
        { "div(1/+0)",      26, 0x00000000U, 0x3F800000U },
        { "div(-1/+0)",     26, 0x00000000U, 0xBF800000U },
        { "div(1/-0)",      26, 0x80000000U, 0x3F800000U },
        { "div(Inf/Inf)",   26, 0x7F800000U, 0x7F800000U },
        { "div(qNaN/1)",    26, 0x3F800000U, 0x7FC00000U },
        { "ln(-1)",         23, 0xBF800000U, 0U },
        { "ln(-0)",         23, 0x80000000U, 0U },
        { "sqrt(-1)",       24, 0xBF800000U, 0U },
        { "sqrt(-0)",       24, 0x80000000U, 0U },
        { "exp(+100)",      22, 0x42C80000U, 0U },
        { "exp(-100)",      22, 0xC2C80000U, 0U },
    };
    Serial.println("[COPEX-IEEE] Edge cases (lo/hi):");
    for (size_t i = 0U; i < sizeof(kEdges) / sizeof(kEdges[0]); i++) {
        uint64_t r = kCopexFns[kEdges[i].mode](kEdges[i].lo, kEdges[i].hi);
        Serial.printf("[COPEX-IEEE] %-14s m=%2u -> %08x/%08x\n",
                      kEdges[i].tag,
                      (unsigned)kEdges[i].mode,
                      (unsigned)(r & 0xFFFFFFFFU),
                      (unsigned)(r >> 32));
    }

    /* Fixed-point modes 0..10 Q-format & input-range sweep */
    static const EdgeCase kFix[] = {
        /* m0: cos/sin Q24*pi wrap & sign */
        { "m0(+0.5)",       0, 0x00800000U, 0U },
        { "m0(-0.5)",       0, 0xFF800000U, 0U },
        { "m0(-1.0)",       0, 0xFF000000U, 0U },
        { "m0(+1.5)",       0, 0x01800000U, 0U },
        { "m0(+2.0)",       0, 0x02000000U, 0U },
        { "m0(+2.5)",       0, 0x02800000U, 0U },
        /* m1: atan2 4 quadrants + INT_MIN */
        { "m1(+,+)",        1, 100U, 100U },
        { "m1(-,+)",        1, (uint32_t)-100, 100U },
        { "m1(-,-)",        1, (uint32_t)-100, (uint32_t)-100 },
        { "m1(+,-)",        1, 100U, (uint32_t)-100 },
        { "m1(MIN,0)",      1, 0x80000000U, 0U },
        /* m2: hypot q-shift & sign */
        { "m2(1,0)",        2, 1U, 0U },
        { "m2(2^30,0)",     2, 0x40000000U, 0U },
        { "m2(MIN,0)",      2, 0x80000000U, 0U },
        { "m2(-100,-100)",  2, (uint32_t)-100, (uint32_t)-100 },
        /* m3: cosh/sinh Q24 range, saturation & wrap */
        { "m3(-1.5)",       3, 0xFE800000U, 0U },
        { "m3(-1.0)",       3, 0xFF000000U, 0U },
        { "m3(-0.5)",       3, 0xFF800000U, 0U },
        { "m3(+1.11)",      3, 0x011C28F6U, 0U },
        { "m3(+1.12)",      3, 0x011EB852U, 0U },
        { "m3(+1.5)",       3, 0x01800000U, 0U },
        { "m3(+8.0)",       3, 0x08000000U, 0U },
        { "m3(+15.5)",      3, 0x0F800000U, 0U },
        { "m3(+16.0)",      3, 0x10000000U, 0U },
        /* m4/m5: atanh & sqrt(x^2-y^2)*Kh signs & limit */
        { "m4(1000,500)",   4, 1000U, 500U },
        { "m4(-1000,500)",  4, (uint32_t)-1000, 500U },
        { "m4(-1000,-500)", 4, (uint32_t)-1000, (uint32_t)-500 },
        { "m4(1000,-500)",  4, 1000U, (uint32_t)-500 },
        { "m4(1000,800)",   4, 1000U, 800U },
        { "m4(1000,810)",   4, 1000U, 810U },
        { "m5(1000,500)",   5, 1000U, 500U },
        { "m5(-1000,-500)", 5, (uint32_t)-1000, (uint32_t)-500 },
        { "m5(1000,800)",   5, 1000U, 800U },
        { "m5(1000,810)",   5, 1000U, 810U },
        /* m6: exp Q24 range & wrap */
        { "m6(-20.0)",      6, 0xEC000000U, 0U },
        { "m6(-16.0)",      6, 0xF0000000U, 0U },
        { "m6(-15.5)",      6, 0xF0800000U, 0U },
        { "m6(-10.0)",      6, 0xF6000000U, 0U },
        { "m6(-1.0)",       6, 0xFF000000U, 0U },
        { "m6(+15.5)",      6, 0x0F800000U, 0U },
        { "m6(+16.0)",      6, 0x10000000U, 0U },
        { "m6(+16.5)",      6, 0x10800000U, 0U },
        { "m6(+20.0)",      6, 0x14000000U, 0U },
        { "m6(+31.5)",      6, 0x1F800000U, 0U },
        /* m7/m8: ln & sqrt input q_in = y bit-width & signedness */
        { "m7(2^24,q=0)",   7, 0x01000000U, 0U },
        { "m7(2^24,q=24)",  7, 0x01000000U, 24U },
        { "m7(2^24,q=31)",  7, 0x01000000U, 31U },
        { "m7(2^24,q=32)",  7, 0x01000000U, 32U },
        { "m7(2^24,q=63)",  7, 0x01000000U, 63U },
        { "m7(2^24,q=64)",  7, 0x01000000U, 64U },
        { "m7(2^24,q=127)", 7, 0x01000000U, 127U },
        { "m7(2^24,q=-1)",  7, 0x01000000U, 0xFFFFFFFFU },
        { "m7(-16,q=0)",    7, (uint32_t)-16, 0U },
        { "m8(2^24,q=0)",   8, 0x01000000U, 0U },
        { "m8(2^24,q=24)",  8, 0x01000000U, 24U },
        { "m8(2^24,q=31)",  8, 0x01000000U, 31U },
        { "m8(2^24,q=32)",  8, 0x01000000U, 32U },
        { "m8(2^24,q=63)",  8, 0x01000000U, 63U },
        { "m8(2^24,q=-1)",  8, 0x01000000U, 0xFFFFFFFFU },
        { "m8(-16,q=0)",    8, (uint32_t)-16, 0U },
        /* m9/m10: mul & div signs */
        { "m9(-1000,500)",  9, (uint32_t)-1000, 500U },
        { "m9(-1000,-500)", 9, (uint32_t)-1000, (uint32_t)-500 },
        { "m10(-1000,500)", 10, (uint32_t)-1000, 500U },
        { "m10(-1000,-500)",10, (uint32_t)-1000, (uint32_t)-500 },
        { "m10(1000,-500)", 10, 1000U, (uint32_t)-500 },
    };
    Serial.println("[COPEX-FIX] Modes 0..10 Q-format & range (lo/hi):");
    for (size_t i = 0U; i < sizeof(kFix) / sizeof(kFix[0]); i++) {
        uint64_t r = kCopexFns[kFix[i].mode](kFix[i].lo, kFix[i].hi);
        Serial.printf("[COPEX-FIX] %-16s m=%2u -> %08x/%08x\n",
                      kFix[i].tag,
                      (unsigned)kFix[i].mode,
                      (unsigned)(r & 0xFFFFFFFFU),
                      (unsigned)(r >> 32));
    }
}

#if !defined(__x86_64__) && !defined(__aarch64__) && !defined(__arm__)
static __attribute__((noinline)) uint64_t probe_madd_ssat(uint32_t lo, uint32_t hi, uint32_t s, uint32_t *psr_out)
{
    register uint32_t r0 __asm__("r0") = lo;
    register uint32_t r1 __asm__("r1") = hi;
    register uint32_t r2 __asm__("r2") = s;
    uint32_t psr = 0U;
    __asm__ volatile (
        ".short 0xe5c1, 0x0129\n\t" /* r1_r0 += r2.l,r2.h *|* 1 (ssat) */
        "%2 = psr\n\t"
        : "+r"(r0), "+r"(r1), "=r"(psr)
        : "r"(r2)
        : "memory"
    );
    if (psr_out) *psr_out = psr;
    return ((uint64_t)r1 << 32) | (uint64_t)r0;
}

static __attribute__((noinline)) uint64_t probe_madd_usat(uint32_t lo, uint32_t hi, uint32_t s, uint32_t *psr_out)
{
    register uint32_t r0 __asm__("r0") = lo;
    register uint32_t r1 __asm__("r1") = hi;
    register uint32_t r2 __asm__("r2") = s;
    uint32_t psr = 0U;
    __asm__ volatile (
        ".short 0xe5c0, 0x0129\n\t" /* r1_r0 += r2.l,r2.h *|* 1 (usat) */
        "%2 = psr\n\t"
        : "+r"(r0), "+r"(r1), "=r"(psr)
        : "r"(r2)
        : "memory"
    );
    if (psr_out) *psr_out = psr;
    return ((uint64_t)r1 << 32) | (uint64_t)r0;
}

static __attribute__((noinline)) uint32_t probe_ld_npc_r_mod0(uint32_t off)
{
    register uint32_t r0 __asm__("r0") = 0U;
    register uint32_t r1 __asm__("r1") = off;
    __asm__ volatile (
        ".balign 4\n\t"
        ".short 0xe860, 0x0100\n\t" /* +0: r0 = [npc + r1] */
        "goto 1f\n\t"               /* +4: 2B short goto over markers */
        ".short 0x0000\n\t"         /* +6: nop */
        ".long 0xAAAA1111\n\t"      /* +8 */
        ".long 0xBBBB2222\n\t"      /* +12 */
        "1:\n\t"
        : "+r"(r0) : "r"(r1) : "memory"
    );
    return r0;
}

static __attribute__((noinline)) uint32_t probe_ld_npc_r_mod2(uint32_t off)
{
    register uint32_t r0 __asm__("r0") = 0U;
    register uint32_t r1 __asm__("r1") = off;
    __asm__ volatile (
        ".balign 4\n\t"
        ".short 0x0000\n\t"         /* +0: nop */
        ".short 0xe860, 0x0100\n\t" /* +2: r0 = [npc + r1] */
        "goto 1f\n\t"               /* +6: 2B short goto over markers */
        ".long 0xAAAA1111\n\t"      /* +8 */
        ".long 0xBBBB2222\n\t"      /* +12 */
        "1:\n\t"
        : "+r"(r0) : "r"(r1) : "memory"
    );
    return r0;
}

static __attribute__((noinline)) uint64_t probe_rep_reg(uint32_t cnt)
{
    register uint32_t r0 __asm__("r0") = cnt;
    register uint32_t r1 __asm__("r1") = 0U;
    __asm__ volatile (
        ".short 0x0300, 0x8119\n\t" /* rep 2 r0 { r1 += 1 } */
        : "+r"(r0), "+r"(r1) :: "memory"
    );
    return ((uint64_t)r0 << 32) | (uint64_t)r1;
}

static __attribute__((noinline)) uint64_t probe_par_alu16(uint32_t a, uint32_t b)
{
    register uint32_t r0 __asm__("r0") = a;
    register uint32_t r1 __asm__("r1") = b;
    register uint32_t r2 __asm__("r2") = 0U;
    __asm__ volatile (
        ".short 0xdc01, 0x1c1a\n\t" /* r1 = r0 + r0 # ; r2 = r1 + r1 */
        : "+r"(r1), "+r"(r2) : "r"(r0) : "memory"
    );
    return ((uint64_t)r1 << 32) | (uint64_t)r2;
}

static __attribute__((noinline)) uint64_t probe_par_alu32(uint32_t a, uint32_t b)
{
    register uint32_t r0 __asm__("r0") = a;
    register uint32_t r1 __asm__("r1") = b;
    register uint32_t r2 __asm__("r2") = 0U;
    __asm__ volatile (
        ".short 0xdc01, 0xe102, 0x1100\n\t" /* r1 = r0 + r0 # ; r2 = r1 + 256 */
        : "+r"(r1), "+r"(r2) : "r"(r0) : "memory"
    );
    return ((uint64_t)r1 << 32) | (uint64_t)r2;
}

static __attribute__((noinline)) uint32_t probe_nest_rep_if(uint32_t cond)
{
    register uint32_t r0 __asm__("r0") = cond;
    register uint32_t r2 __asm__("r2") = 0U;
    __asm__ volatile (
        ".short 0x8220, 0xea10, 0x0000, 0x812a\n\t" /* rep 6 3 { if ((r0 & r0) == 0) { r2 += 1 } } */
        : "+r"(r2) : "r"(r0) : "memory"
    );
    return r2;
}

static __attribute__((noinline)) uint32_t probe_nest_if_if(uint32_t c0, uint32_t c1)
{
    register uint32_t r0 __asm__("r0") = c0;
    register uint32_t r1 __asm__("r1") = c1;
    register uint32_t r2 __asm__("r2") = 0U;
    __asm__ volatile (
        ".short 0xea10, 0x4000, 0xea11, 0x0100, 0x812a\n\t"
        : "+r"(r2) : "r"(r0), "r"(r1) : "memory"
    );
    return r2;
}

static __attribute__((noinline)) uint32_t probe_nest_if_rep(uint32_t cond)
{
    register uint32_t r0 __asm__("r0") = cond;
    register uint32_t r2 __asm__("r2") = 0U;
    __asm__ volatile (
        ".short 0xea10, 0x4000, 0x8100, 0x812a\n\t" /* if ((r0&r0)==0) { rep 2 2 { r2 += 1 } } */
        : "+r"(r2) : "r"(r0) : "memory"
    );
    return r2;
}

static __attribute__((noinline)) uint32_t probe_nest_rep_rep(void)
{
    register uint32_t r2 __asm__("r2") = 0U;
    __asm__ volatile (
        ".short 0x8110, 0x8100, 0x812a\n\t" /* rep 4 2 { rep 2 2 { r2 += 1 } } */
        : "+r"(r2) :: "memory"
    );
    return r2;
}

static __attribute__((noinline)) void probe_push_plain_loop(uint32_t n)
{
    for (uint32_t i = 0U; i < n; i++) {
        __asm__ volatile (
            ".short 0xe8d8, 0x000f\n\t" /* [--sp] = {r3-r0} */
            ".short 0x0440\n\t"         /* {r3-r0} = [sp++] */
            ::: "memory"
        );
    }
}

static __attribute__((noinline)) void probe_push_c_loop(uint32_t n)
{
    for (uint32_t i = 0U; i < n; i++) {
        __asm__ volatile (
            ".short 0xe8dc, 0x000f\n\t" /* [--sp] = {r3-r0} (c) */
            ".short 0x0440\n\t"         /* {r3-r0} = [sp++] */
            ::: "memory"
        );
    }
}
#endif

static void run_isa_gap_probe(void)
{
#if !defined(__x86_64__) && !defined(__aarch64__) && !defined(__arm__)
    Serial.println("[ISA-GAP] Starting Tier-1 hardware probes...");

    /* 1. madd.mul2.prhrhi.{ssat,usat} 32-bit clamping */
    uint32_t psr0 = 0U, psr1 = 0U, psr2 = 0U;
    uint64_t ms1 = probe_madd_ssat(0x80000010U, 0x80000010U, 0xFF9CFF9CU, &psr0);
    uint64_t ms2 = probe_madd_ssat(0x7FFFFFF0U, 0x00000000U, 0x00640064U, &psr1);
    uint64_t mu1 = probe_madd_usat(0xFFFFFFF0U, 0x00000000U, 0x00640064U, &psr2);
    Serial.printf("[ISA-GAP] madd.ssat(-ovf,-ovf): lo=%08x hi=%08x psr=%08x\n",
                  (unsigned)(ms1 & 0xFFFFFFFFU), (unsigned)(ms1 >> 32), (unsigned)psr0);
    Serial.printf("[ISA-GAP] madd.ssat(+ovf, ok ): lo=%08x hi=%08x psr=%08x\n",
                  (unsigned)(ms2 & 0xFFFFFFFFU), (unsigned)(ms2 >> 32), (unsigned)psr1);
    Serial.printf("[ISA-GAP] madd.usat(+ovf, ok ): lo=%08x hi=%08x psr=%08x\n",
                  (unsigned)(mu1 & 0xFFFFFFFFU), (unsigned)(mu1 >> 32), (unsigned)psr2);
    delay(15);

    /* 2. ld.w.npc.r at pc % 4 == 0 (off=4) */
    uint32_t npc0 = probe_ld_npc_r_mod0(4U);
    Serial.printf("[ISA-GAP] ld.w.npc.r mod0(off=4): %08x (expect aaaa1111)\n", (unsigned)npc0);
    delay(15);

    /* 3. push.rmask vs push.rmask.c timing */
    uint32_t t0 = micros();
    probe_push_plain_loop(50000U);
    uint32_t dt_plain = (uint32_t)(micros() - t0);
    uint32_t t1 = micros();
    probe_push_c_loop(50000U);
    uint32_t dt_c = (uint32_t)(micros() - t1);
    Serial.printf("[ISA-GAP] push.rmask x50000: plain=%uus  (c)=%uus\n",
                  (unsigned)dt_plain, (unsigned)dt_c);

    /* 4. Nested blocks */
    Serial.printf("[ISA-GAP] nest rep_if: c=0->%u c=1->%u (expect 3, 0)\n",
                  (unsigned)probe_nest_rep_if(0U), (unsigned)probe_nest_rep_if(1U));
    delay(10);
    Serial.println("[ISA-GAP] testing nest if_if...");
    delay(10);
    Serial.printf("[ISA-GAP] nest if_if: (0,0)->%u (0,1)->%u (1,0)->%u (1,1)->%u\n",
                  (unsigned)probe_nest_if_if(0U, 0U), (unsigned)probe_nest_if_if(0U, 1U),
                  (unsigned)probe_nest_if_if(1U, 0U), (unsigned)probe_nest_if_if(1U, 1U));
    delay(10);
    Serial.println("[ISA-GAP] testing nest if_rep...");
    delay(10);
    Serial.printf("[ISA-GAP] nest if_rep: c=0->%u c=1->%u\n",
                  (unsigned)probe_nest_if_rep(0U), (unsigned)probe_nest_if_rep(1U));
    delay(10);
    Serial.println("[ISA-GAP] testing nest rep_rep...");
    delay(10);
    Serial.printf("[ISA-GAP] nest rep_rep: %u\n", (unsigned)probe_nest_rep_rep());
    delay(10);

    /* 5. Parallel pair A # / B with non-load/store B */
    Serial.println("[ISA-GAP] testing par_alu16 (a=10,b=3: par=>r1=20,r2=6 seq=>r1=20,r2=40)...");
    delay(10);
    uint64_t p16 = probe_par_alu16(10U, 3U);
    Serial.printf("[ISA-GAP] par_alu16: r1=%u r2=%u\n", (unsigned)(p16 >> 32), (unsigned)(p16 & 0xFFFFFFFFU));
    delay(10);
    Serial.println("[ISA-GAP] testing par_alu32 (a=10,b=3: par=>r1=20,r2=259 seq=>r1=20,r2=276)...");
    delay(10);
    uint64_t p32 = probe_par_alu32(10U, 3U);
    Serial.printf("[ISA-GAP] par_alu32: r1=%u r2=%u\n", (unsigned)(p32 >> 32), (unsigned)(p32 & 0xFFFFFFFFU));
    delay(10);

    /* 6. rep with count 3, 1, 0 */
    uint64_t rr3 = probe_rep_reg(3U);
    uint64_t rr1 = probe_rep_reg(1U);
    Serial.printf("[ISA-GAP] rep(3): iters=%u rem=%u | rep(1): iters=%u rem=%u\n",
                  (unsigned)(rr3 & 0xFFFFFFFFU), (unsigned)(rr3 >> 32),
                  (unsigned)(rr1 & 0xFFFFFFFFU), (unsigned)(rr1 >> 32));
    Serial.println("[ISA-GAP] testing rep(0)...");
    delay(15);
    uint64_t rr0 = probe_rep_reg(0U);
    Serial.printf("[ISA-GAP] rep(0): iters=%u rem=%u\n",
                  (unsigned)(rr0 & 0xFFFFFFFFU), (unsigned)(rr0 >> 32));
    delay(15);

    /* 7. ld.w.npc.r at pc % 4 == 2 (run last in case of alignment reset) */
    Serial.println("[ISA-GAP] testing ld.w.npc.r mod2(off=4)...");
    delay(15);
    uint32_t npc2 = probe_ld_npc_r_mod2(4U);
    Serial.printf("[ISA-GAP] ld.w.npc.r mod2(off=4): %08x (aaaa1111=>pc+2, bbbb2222=>pc+6)\n", (unsigned)npc2);
    Serial.println("[ISA-GAP] Done!");
#endif
}

static void run_copex_benchmark(void)
{
    enum { kSamples = 256, kRepeats = 8, kTotal = kSamples * kRepeats };
    static float xs[kSamples];
    static float ys[kSamples];
    static float pos[kSamples];

    for (int i = 0; i < kSamples; i++) {
        float t = (float)i / (float)kSamples; /* [0, 1) */
        xs[i] = -3.0f + 6.0f * t;             /* [-3.0, +3.0) */
        ys[i] = -2.0f + 4.0f * t + 0.13f;     /* non-zero varied */
        pos[i] = 0.05f + 20.0f * t;           /* [0.05, 20.05) */
    }

    volatile float sink_sw = 0.0f;
    volatile float sink_hw = 0.0f;
    volatile int32_t sink_fix = 0;

    auto report = [](const char *name, uint32_t sw_us, uint32_t hw_us, float max_abs, float max_rel) {
        uint32_t sp10 = (hw_us > 0U) ? ((sw_us * 10U + hw_us / 2U) / hw_us) : 0U;
        uint32_t abs_e6 = (uint32_t)(max_abs * 1000000.0f + 0.5f);
        uint32_t rel_ppm = (uint32_t)(max_rel * 1000000.0f + 0.5f);
        Serial.printf("[BENCH] %-8s libm=%5uus  copex=%4uus  speedup=%2u.%ux  max_abs=0.%06u  max_rel=%u ppm\n",
                      name, (unsigned)sw_us, (unsigned)hw_us,
                      (unsigned)(sp10 / 10U), (unsigned)(sp10 % 10U),
                      (unsigned)abs_e6, (unsigned)rel_ppm);
    };

    Serial.printf("[BENCH] copex vs libm (%u calls each, AC791N @ 320MHz):\n", (unsigned)kTotal);

    /* 1. sinf */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += sinf(xs[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_sinf(xs[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = sinf(xs[i]), got = ac79_fast_sinf(xs[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            float den = fabsf(ref) > 0.1f ? fabsf(ref) : 0.1f;
            if (d / den > mr) mr = d / den;
        }
        report("sinf", sw_us, hw_us, ma, mr);
    }

    /* 2. cosf */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += cosf(xs[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_cosf(xs[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = cosf(xs[i]), got = ac79_fast_cosf(xs[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            float den = fabsf(ref) > 0.1f ? fabsf(ref) : 0.1f;
            if (d / den > mr) mr = d / den;
        }
        report("cosf", sw_us, hw_us, ma, mr);
    }

    /* 3. expf */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += expf(xs[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_expf(xs[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = expf(xs[i]), got = ac79_fast_expf(xs[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            if (d / ref > mr) mr = d / ref;
        }
        report("expf", sw_us, hw_us, ma, mr);
    }

    /* 4. logf */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += logf(pos[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_logf(pos[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = logf(pos[i]), got = ac79_fast_logf(pos[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            float den = fabsf(ref) > 0.1f ? fabsf(ref) : 0.1f;
            if (d / den > mr) mr = d / den;
        }
        report("logf", sw_us, hw_us, ma, mr);
    }

    /* 5. sqrtf */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += sqrtf(pos[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_sqrtf(pos[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = sqrtf(pos[i]), got = ac79_fast_sqrtf(pos[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            if (d / ref > mr) mr = d / ref;
        }
        report("sqrtf", sw_us, hw_us, ma, mr);
    }

    /* 6. atan2f */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += atan2f(ys[i], xs[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_atan2f(ys[i], xs[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = atan2f(ys[i], xs[i]), got = ac79_fast_atan2f(ys[i], xs[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            float den = fabsf(ref) > 0.1f ? fabsf(ref) : 0.1f;
            if (d / den > mr) mr = d / den;
        }
        report("atan2f", sw_us, hw_us, ma, mr);
    }

    /* 7. hypotf */
    {
        uint32_t t0 = micros();
        float acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += hypotf(xs[i], ys[i]);
        }
        uint32_t sw_us = (uint32_t)(micros() - t0);
        sink_sw = acc;

        t0 = micros();
        acc = 0.0f;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fast_hypotf(xs[i], ys[i]);
        }
        uint32_t hw_us = (uint32_t)(micros() - t0);
        sink_hw = acc;

        float ma = 0.0f, mr = 0.0f;
        for (int i = 0; i < kSamples; i++) {
            float ref = hypotf(xs[i], ys[i]), got = ac79_fast_hypotf(xs[i], ys[i]);
            float d = fabsf(got - ref);
            if (d > ma) ma = d;
            if (d / ref > mr) mr = d / ref;
        }
        report("hypotf", sw_us, hw_us, ma, mr);
    }

    /* 8. Fixed-point ln (mode 7) throughput */
    {
        uint32_t t0 = micros();
        int32_t acc = 0;
        for (int r = 0; r < kRepeats; r++) {
            for (int i = 0; i < kSamples; i++) acc += ac79_fix_ln_q24((i + 1) << 16, 16);
        }
        uint32_t fix_us = (uint32_t)(micros() - t0);
        sink_fix = acc;
        Serial.printf("[BENCH] fix_ln   copex=%4uus (%u calls, ~%u ns/call, sink=%d)\n",
                      (unsigned)fix_us, (unsigned)kTotal,
                      (unsigned)((fix_us * 1000U) / kTotal), (int)sink_fix);
    }
    (void)sink_sw;
    (void)sink_hw;
}

void setup(void)
{
    Serial.begin(115200U);
    Serial.waitConnected(5000U);
    delay(150);

    init_nvs_identity();
    run_opus_benchmark();
    init_kws_from_littlefs();

    if (!s_xiaozhi.begin(s_client_id)) {
        Serial.println("[XZ] XiaozhiClient::begin failed!");
    }
    s_xiaozhi.setVolume(s_saved_volume);
    s_xiaozhi.setListenMode((XiaozhiListenMode)s_saved_mode);
    s_xiaozhi.setWakeWordEngine(&s_kws);

    s_xiaozhi.playChime(880U, 1320U, 100U);

    s_wm.setConnectTimeout(30000U);
    if (s_wm.autoConnect("AC79-Xiaodu-Setup", nullptr, WIFI_TEST_SSID, WIFI_TEST_PWD, false)) {
        Serial.printf("[WIFI] MAC=%s (src=%s) ip=", WiFi.macAddress().c_str(), ac79_get_device_mac_source());
        Serial.print(WiFi.localIP());
        Serial.print(" gw=");
        Serial.print(WiFi.gatewayIP());
        Serial.print(" dns=");
        Serial.print(WiFi.dnsIP());
        Serial.printf(" rssi=%d ch=%d\n", (int)WiFi.RSSI(), (int)WiFi.channel());
        s_xiaozhi.playChime(1046U, 1568U, 90U);

        run_sntp_sync();
        if (s_xiaozhi.fetchOta() && !s_xiaozhi.needsActivation()) {
            (void)s_xiaozhi.connect();
        }
    } else {
        Serial.println("[WIFI] not connected (send 'c' for SoftAP portal or pass -DWIFI_TEST_SSID=...)");
        s_xiaozhi.playChime(523U, 392U, 90U);
    }
    print_status();
    Serial.println("[KEY] K6=Talk/Stop/Interrupt K9=Volume K6+K9=Mode(realtime/auto/manual) K11=Status");
    Serial.println("[CMD] k=talk a=abort m=mode v=vol u=enroll_kws x=clear_kws p=kws_log l=ble g=copex i=isa_gap j=bench z=llvm23 e=aec r=mic d=diag t=tone o=opus f=fs n=sntp c=portal w=reconnect s=status b=boot");
    s_last_hb_ms = millis();
}

void loop(void)
{
    s_xiaozhi.poll();

    uint16_t raw = 0U;
    ButtonId pressed = Button.poll(&raw);
    if (pressed != BTN_NONE) {
        Serial.printf("[KEY] %s (raw=%u)\n", Button.name(pressed), (unsigned)raw);
        switch (pressed) {
        case BTN_K6:
            s_xiaozhi.toggleTalk();
            break;
        case BTN_K9: {
            uint16_t v = s_xiaozhi.cycleVolume();
            Serial.printf("[KEY] Volume -> %u (%u%%)\n",
                          (unsigned)v, (unsigned)s_xiaozhi.volumePercent());
            play_volume_chime(v);
            break;
        }
        case BTN_K6_K9: {
            XiaozhiListenMode m = s_xiaozhi.cycleListenMode();
            play_mode_chime(m);
            break;
        }
        case BTN_K11:
            print_status();
            break;
        default:
            break;
        }
        s_last_hb_ms = millis();
    }

    while (Serial.available() > 0) {
        int ch = Serial.read();
        if (ch < 0) {
            break;
        }
        switch (ch) {
        case 'k':
            s_xiaozhi.toggleTalk();
            break;
        case 'a':
            s_xiaozhi.abortSpeaking("serial_abort");
            break;
        case 'm': {
            XiaozhiListenMode m = s_xiaozhi.cycleListenMode();
            play_mode_chime(m);
            break;
        }
        case 'v': {
            uint16_t v = s_xiaozhi.cycleVolume();
            Serial.printf("[CMD] Volume -> %u (%u%%)\n",
                          (unsigned)v, (unsigned)s_xiaozhi.volumePercent());
            play_volume_chime(v);
            break;
        }
        case 'o':
            run_opus_benchmark();
            break;
        case 'f':
            run_littlefs_self_test();
            break;
        case 'n':
            run_sntp_sync();
            break;
        case 'c':
            if (s_wm.startConfigPortal("AC79-Xiaodu-Setup")) {
                s_xiaozhi.playChime(1046U, 1568U, 90U);
                run_sntp_sync();
                if (s_xiaozhi.fetchOta() && !s_xiaozhi.needsActivation()) {
                    (void)s_xiaozhi.connect();
                }
            }
            break;
        case 'r':
            run_mic_loopback_test();
            break;
        case 'e':
            run_aec_loopback_test(false);
            break;
        case 'E':
            run_aec_loopback_test(true);
            break;
        case 'u':
            run_kws_enroll();
            break;
        case 'x':
            clear_kws_templates();
            break;
        case 'l':
            run_ble_test();
            break;
        case 'g':
            run_copex_probe();
            break;
        case 'i':
            run_isa_gap_probe();
            break;
        case 'j':
            run_copex_benchmark();
            break;
        case 'z':
            run_llvm23_hw_verify();
            break;
        case 'p':
            s_xiaozhi.setWakeWordVerbose(!s_xiaozhi.isWakeWordVerbose());
            Serial.printf("[KWS] verbose=%d (thr=%d)\n",
                          s_xiaozhi.isWakeWordVerbose() ? 1 : 0,
                          (int)s_kws.dtw().threshold());
            break;
        case 'w':
            if (s_xiaozhi.fetchOta() && !s_xiaozhi.needsActivation()) {
                (void)s_xiaozhi.connect();
            }
            break;
        case 's':
            print_status();
            break;
        case 'd':
            print_audio_diag();
            break;
        case 't':
            run_tone_silence_test();
            break;
        case 'b':
            persist_settings_if_needed(true);
            Serial.println("[CDC] Rebooting to bootloader...");
            delay(50);
            Power.rebootToBootloader();
            break;
        default:
            break;
        }
        s_last_hb_ms = millis();
    }

    uint32_t now_ms = millis();
    persist_settings_if_needed(false);
    check_low_battery(now_ms);
    if ((uint32_t)(now_ms - s_last_hb_ms) >= 10000U) {
        s_last_hb_ms = now_ms;
        Serial.printf("[HB] ms=%u free=%u xz=%s ws=%d tx=%u rx=%u\n",
                      (unsigned)now_ms,
                      (unsigned)Power.freeHeap(),
                      s_xiaozhi.stateName(),
                      s_xiaozhi.isConnected() ? 1 : 0,
                      (unsigned)s_xiaozhi.stats().tx_frames,
                      (unsigned)s_xiaozhi.stats().rx_frames);
    }
    delay((s_xiaozhi.state() == XZ_SPEAKING || s_xiaozhi.state() == XZ_LISTENING) ? 2 : 10);
}
