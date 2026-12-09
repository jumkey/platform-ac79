#include "SNTP.h"
#include "Arduino.h"
#include "WiFi.h"

#include <cstring>

static const uint32_t kNtpUnixEpochOffset = 2208988800UL;

static bool s_synced = false;
static uint32_t s_base_utc_sec = 0U;
static uint32_t s_base_ms = 0U;
static int32_t s_tz_offset_sec = 0;

static bool query_ntp_server(const char *host, uint32_t *out_utc)
{
    if (host == nullptr || host[0] == '\0' || out_utc == nullptr) {
        return false;
    }

    WiFiUDP udp;
    if (!udp.begin(0U)) {
        return false;
    }

    uint8_t pkt[48];
    std::memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x23U; /* LI=0, VN=4, Mode=3 (client) */

    if (!udp.beginPacket(host, 123U)) {
        udp.stop();
        return false;
    }
    udp.write(pkt, sizeof(pkt));
    if (!udp.endPacket()) {
        udp.stop();
        return false;
    }

    uint32_t start = millis();
    while ((uint32_t)(millis() - start) < 3000U) {
        int n = udp.parsePacket();
        if (n >= 48) {
            uint8_t rx[48];
            int got = udp.read(rx, sizeof(rx));
            udp.stop();
            if (got < 48) {
                return false;
            }
            uint32_t sec1900 = ((uint32_t)rx[40] << 24) |
                               ((uint32_t)rx[41] << 16) |
                               ((uint32_t)rx[42] << 8)  |
                               ((uint32_t)rx[43]);
            if (sec1900 < kNtpUnixEpochOffset) {
                return false;
            }
            *out_utc = sec1900 - kNtpUnixEpochOffset;
            return true;
        }
        delay(20);
    }

    udp.stop();
    return false;
}

bool configTime(int32_t gmtOffset_sec, int32_t daylightOffset_sec,
                const char *server1, const char *server2, const char *server3)
{
    s_tz_offset_sec = gmtOffset_sec + daylightOffset_sec;
    if (!WiFi.isConnected()) {
        return false;
    }

    const char *servers[3] = { server1, server2, server3 };
    for (int i = 0; i < 3; i++) {
        uint32_t utc = 0U;
        if (query_ntp_server(servers[i], &utc)) {
            s_base_utc_sec = utc;
            s_base_ms = millis();
            s_synced = true;
            return true;
        }
    }
    return false;
}

bool sntpIsSynced(void)
{
    return s_synced;
}

uint32_t sntpEpochUTC(void)
{
    if (!s_synced) {
        return 0U;
    }
    uint32_t elapsed_sec = (uint32_t)(millis() - s_base_ms) / 1000U;
    return s_base_utc_sec + elapsed_sec;
}

uint32_t sntpEpochLocal(void)
{
    if (!s_synced) {
        return 0U;
    }
    return (uint32_t)((int64_t)sntpEpochUTC() + (int64_t)s_tz_offset_sec);
}

static bool is_leap_year(int y)
{
    return ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0);
}

bool getLocalTime(struct ac79_tm *info, uint32_t ms_timeout)
{
    if (info == nullptr) {
        return false;
    }
    uint32_t start = millis();
    while (!s_synced && (uint32_t)(millis() - start) < ms_timeout) {
        delay(20);
    }
    if (!s_synced) {
        return false;
    }

    uint32_t t = sntpEpochLocal();
    info->tm_sec = (int)(t % 60U);
    t /= 60U;
    info->tm_min = (int)(t % 60U);
    t /= 60U;
    info->tm_hour = (int)(t % 24U);
    uint32_t days = t / 24U;

    info->tm_wday = (int)((days + 4U) % 7U); /* 1970-01-01 was Thursday (4) */

    int year = 1970;
    for (;;) {
        uint32_t dy = is_leap_year(year) ? 366U : 365U;
        if (days < dy) {
            break;
        }
        days -= dy;
        year++;
    }
    info->tm_year = year - 1900;

    static const uint8_t mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int mon = 0;
    for (mon = 0; mon < 12; mon++) {
        uint32_t dm = mdays[mon];
        if (mon == 1 && is_leap_year(year)) {
            dm = 29U;
        }
        if (days < dm) {
            break;
        }
        days -= dm;
    }
    info->tm_mon = mon;
    info->tm_mday = (int)days + 1;
    return true;
}
