#ifndef AC79_CORE_PREFERENCES_H
#define AC79_CORE_PREFERENCES_H

#include "WString.h"
#include <stddef.h>
#include <stdint.h>

/**
 * ESP32-compatible non-volatile key-value store backed by ping-pong 4 KiB
 * sectors inside Bank 2's dedicated NVS tail (0x7F0000..0x7FE000).
 */
class Preferences {
public:
    Preferences() = default;
    ~Preferences();

    Preferences(const Preferences &) = delete;
    Preferences &operator=(const Preferences &) = delete;

    bool begin(const char *name, bool readOnly = false);
    void end(void);
    bool clear(void);
    bool remove(const char *key);
    bool isKey(const char *key);

    size_t putString(const char *key, const char *value);
    size_t putString(const char *key, const String &value);
    String getString(const char *key, const String &defaultValue = String(""));
    size_t getString(const char *key, char *value, size_t maxLen);

    size_t putUInt(const char *key, uint32_t value);
    uint32_t getUInt(const char *key, uint32_t defaultValue = 0U);

    size_t putInt(const char *key, int32_t value);
    int32_t getInt(const char *key, int32_t defaultValue = 0);

    size_t putBool(const char *key, bool value);
    bool getBool(const char *key, bool defaultValue = false);

    size_t putBytes(const char *key, const void *value, size_t len);
    size_t getBytesLength(const char *key);
    size_t getBytes(const char *key, void *buf, size_t maxLen);

private:
    bool started_ = false;
    bool read_only_ = false;
    char ns_[16] = {0};
    uint8_t *sector_ = nullptr;
    int active_slot_ = -1;
    uint32_t active_seq_ = 0U;
    uint32_t used_bytes_ = 0U;

    bool loadActiveSector(void);
    bool commit(void);
    int buildFullKey(const char *key, char *out, size_t cap) const;
    int findRecord(const char *full_key, size_t full_len, uint8_t *type_out,
                   const uint8_t **val_out, uint16_t *val_len_out) const;
    bool upsertRecord(const char *key, uint8_t type, const void *val, uint16_t val_len);
};

#endif /* AC79_CORE_PREFERENCES_H */
