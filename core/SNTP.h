#ifndef AC79_CORE_SNTP_H
#define AC79_CORE_SNTP_H

#include <stdint.h>

struct ac79_tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;   /* 0..11 */
    int tm_year;  /* years since 1900 */
    int tm_wday;  /* 0=Sun..6=Sat */
};

/**
 * Configure timezone and sync wall-clock time via RFC 4330 SNTP over WiFiUDP.
 * Example (CST / UTC+8): configTime(8 * 3600, 0, "ntp.aliyun.com", "pool.ntp.org");
 */
bool configTime(int32_t gmtOffset_sec, int32_t daylightOffset_sec,
                const char *server1 = "ntp.aliyun.com",
                const char *server2 = "pool.ntp.org",
                const char *server3 = nullptr);

/**
 * Returns true if wall-clock time has been synchronized at least once.
 */
bool sntpIsSynced(void);

/**
 * Current UTC Unix epoch in seconds (0 if not yet synced).
 */
uint32_t sntpEpochUTC(void);

/**
 * Current local Unix epoch in seconds (UTC + gmtOffset + daylightOffset).
 */
uint32_t sntpEpochLocal(void);

/**
 * Fill broken-down local time struct (ESP32-style getLocalTime).
 */
bool getLocalTime(struct ac79_tm *info, uint32_t ms_timeout = 0U);

#endif /* AC79_CORE_SNTP_H */
