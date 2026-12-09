#include "Preferences.h"
#include "norflash_nvs.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define PREFS_MAGIC        0x31564E41UL /* "ANV1" */
#define PREFS_SLOT_BYTES   NORFLASH_NVS_SECTOR_SIZE
#define PREFS_PAYLOAD_MAX  (PREFS_SLOT_BYTES - sizeof(prefs_header_t))

enum {
    PREFS_TYPE_BYTES  = 1U,
    PREFS_TYPE_STRING = 2U,
    PREFS_TYPE_UINT32 = 3U,
    PREFS_TYPE_INT32  = 4U,
    PREFS_TYPE_BOOL   = 5U,
};

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t seq;
    uint32_t used_bytes;
    uint32_t crc32;
} prefs_header_t;

typedef struct __attribute__((packed)) {
    uint8_t  key_len;
    uint16_t val_len;
    uint8_t  type;
} prefs_rec_hdr_t;

static uint32_t header_compute_crc(const prefs_header_t *hdr, const uint8_t *payload)
{
    uint32_t crc = 0xFFFFFFFFUL;
    const uint8_t *h = reinterpret_cast<const uint8_t *>(hdr);
    /* Hash magic, seq, used_bytes (12 bytes), then payload[0..used_bytes). */
    for (size_t i = 0U; i < 12U; i++) {
        crc ^= h[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320UL & mask);
        }
    }
    for (size_t i = 0U; i < hdr->used_bytes; i++) {
        crc ^= payload[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320UL & mask);
        }
    }
    return ~crc;
}

static bool slot_is_valid(const uint8_t *sec, uint32_t *seq_out, uint32_t *used_out)
{
    const prefs_header_t *hdr = reinterpret_cast<const prefs_header_t *>(sec);
    if (hdr->magic != PREFS_MAGIC || hdr->used_bytes > PREFS_PAYLOAD_MAX) {
        return false;
    }
    uint32_t expected = header_compute_crc(hdr, sec + sizeof(prefs_header_t));
    if (expected != hdr->crc32) {
        return false;
    }
    *seq_out = hdr->seq;
    *used_out = hdr->used_bytes;
    return true;
}

Preferences::~Preferences()
{
    end();
}

bool Preferences::begin(const char *name, bool readOnly)
{
    end();
    if (name == nullptr || name[0] == '\0') {
        return false;
    }
    std::strncpy(ns_, name, sizeof(ns_) - 1U);
    ns_[sizeof(ns_) - 1U] = '\0';
    read_only_ = readOnly;

    sector_ = static_cast<uint8_t *>(std::malloc(PREFS_SLOT_BYTES));
    if (sector_ == nullptr) {
        return false;
    }
    if (!loadActiveSector()) {
        std::free(sector_);
        sector_ = nullptr;
        return false;
    }
    started_ = true;
    return true;
}

void Preferences::end(void)
{
    if (sector_ != nullptr) {
        std::free(sector_);
        sector_ = nullptr;
    }
    started_ = false;
    active_slot_ = -1;
    active_seq_ = 0U;
    used_bytes_ = 0U;
}

bool Preferences::loadActiveSector(void)
{
    uint8_t *tmp = static_cast<uint8_t *>(std::malloc(PREFS_SLOT_BYTES));
    if (tmp == nullptr) {
        return false;
    }

    int best_slot = -1;
    uint32_t best_seq = 0U;
    uint32_t best_used = 0U;

    for (int slot = 0; slot < 2; slot++) {
        uint32_t off = (uint32_t)slot * PREFS_SLOT_BYTES;
        if (norflash_nvs_read(off, tmp, PREFS_SLOT_BYTES) != 0) {
            continue;
        }
        uint32_t seq = 0U, used = 0U;
        if (slot_is_valid(tmp, &seq, &used)) {
            if (best_slot < 0 || seq >= best_seq) {
                best_slot = slot;
                best_seq = seq;
                best_used = used;
                std::memcpy(sector_, tmp, PREFS_SLOT_BYTES);
            }
        }
    }
    std::free(tmp);

    if (best_slot < 0) {
        std::memset(sector_, 0xFF, PREFS_SLOT_BYTES);
        prefs_header_t *hdr = reinterpret_cast<prefs_header_t *>(sector_);
        hdr->magic = PREFS_MAGIC;
        hdr->seq = 0U;
        hdr->used_bytes = 0U;
        hdr->crc32 = header_compute_crc(hdr, sector_ + sizeof(prefs_header_t));
        active_slot_ = -1;
        active_seq_ = 0U;
        used_bytes_ = 0U;
    } else {
        active_slot_ = best_slot;
        active_seq_ = best_seq;
        used_bytes_ = best_used;
    }
    return true;
}

bool Preferences::commit(void)
{
    if (!started_ || read_only_ || sector_ == nullptr) {
        return false;
    }
    int next_slot = (active_slot_ == 0) ? 1 : 0;
    uint32_t next_off = (uint32_t)next_slot * PREFS_SLOT_BYTES;
    uint32_t next_seq = active_seq_ + 1U;

    prefs_header_t *hdr = reinterpret_cast<prefs_header_t *>(sector_);
    hdr->magic = PREFS_MAGIC;
    hdr->seq = next_seq;
    hdr->used_bytes = used_bytes_;
    hdr->crc32 = header_compute_crc(hdr, sector_ + sizeof(prefs_header_t));

    if (norflash_nvs_erase_sector(next_off) != 0) {
        return false;
    }
    size_t write_len = sizeof(prefs_header_t) + used_bytes_;
    if (norflash_nvs_write(next_off, sector_, write_len) != 0) {
        return false;
    }

    active_slot_ = next_slot;
    active_seq_ = next_seq;
    return true;
}

int Preferences::buildFullKey(const char *key, char *out, size_t cap) const
{
    if (key == nullptr || key[0] == '\0') {
        return -1;
    }
    int n = std::snprintf(out, cap, "%s:%s", ns_, key);
    if (n <= 0 || (size_t)n >= cap) {
        return -1;
    }
    return n;
}

int Preferences::findRecord(const char *full_key, size_t full_len, uint8_t *type_out,
                            const uint8_t **val_out, uint16_t *val_len_out) const
{
    const uint8_t *payload = sector_ + sizeof(prefs_header_t);
    uint32_t pos = 0U;
    while (pos + sizeof(prefs_rec_hdr_t) <= used_bytes_) {
        const prefs_rec_hdr_t *rh = reinterpret_cast<const prefs_rec_hdr_t *>(payload + pos);
        uint32_t rec_size = (uint32_t)sizeof(prefs_rec_hdr_t) + rh->key_len + rh->val_len;
        if (pos + rec_size > used_bytes_) {
            break;
        }
        if (rh->key_len == full_len &&
            std::memcmp(payload + pos + sizeof(prefs_rec_hdr_t), full_key, full_len) == 0) {
            if (type_out != nullptr) {
                *type_out = rh->type;
            }
            if (val_out != nullptr) {
                *val_out = payload + pos + sizeof(prefs_rec_hdr_t) + rh->key_len;
            }
            if (val_len_out != nullptr) {
                *val_len_out = rh->val_len;
            }
            return (int)pos;
        }
        pos += rec_size;
    }
    return -1;
}

bool Preferences::upsertRecord(const char *key, uint8_t type, const void *val, uint16_t val_len)
{
    if (!started_ || read_only_ || sector_ == nullptr) {
        return false;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0 || flen > 47) {
        return false;
    }

    uint8_t *payload = sector_ + sizeof(prefs_header_t);
    int existing_off = findRecord(full, (size_t)flen, nullptr, nullptr, nullptr);
    if (existing_off >= 0) {
        const prefs_rec_hdr_t *rh = reinterpret_cast<const prefs_rec_hdr_t *>(payload + existing_off);
        uint32_t old_size = (uint32_t)sizeof(prefs_rec_hdr_t) + rh->key_len + rh->val_len;
        uint32_t tail_off = (uint32_t)existing_off + old_size;
        if (tail_off < used_bytes_) {
            std::memmove(payload + existing_off, payload + tail_off, used_bytes_ - tail_off);
        }
        used_bytes_ -= old_size;
    }

    uint32_t new_size = (uint32_t)sizeof(prefs_rec_hdr_t) + (uint32_t)flen + val_len;
    if (used_bytes_ + new_size > PREFS_PAYLOAD_MAX) {
        return false;
    }

    prefs_rec_hdr_t nh;
    nh.key_len = (uint8_t)flen;
    nh.val_len = val_len;
    nh.type = type;
    std::memcpy(payload + used_bytes_, &nh, sizeof(nh));
    std::memcpy(payload + used_bytes_ + sizeof(nh), full, (size_t)flen);
    if (val_len > 0U && val != nullptr) {
        std::memcpy(payload + used_bytes_ + sizeof(nh) + flen, val, val_len);
    }
    used_bytes_ += new_size;
    return commit();
}

bool Preferences::clear(void)
{
    if (!started_ || read_only_ || sector_ == nullptr) {
        return false;
    }
    uint8_t *payload = sector_ + sizeof(prefs_header_t);
    char prefix[20];
    int plen = std::snprintf(prefix, sizeof(prefix), "%s:", ns_);
    if (plen <= 0) {
        return false;
    }

    uint32_t pos = 0U;
    while (pos + sizeof(prefs_rec_hdr_t) <= used_bytes_) {
        const prefs_rec_hdr_t *rh = reinterpret_cast<const prefs_rec_hdr_t *>(payload + pos);
        uint32_t rec_size = (uint32_t)sizeof(prefs_rec_hdr_t) + rh->key_len + rh->val_len;
        if (pos + rec_size > used_bytes_) {
            break;
        }
        if (rh->key_len >= (uint8_t)plen &&
            std::memcmp(payload + pos + sizeof(prefs_rec_hdr_t), prefix, (size_t)plen) == 0) {
            uint32_t tail = pos + rec_size;
            if (tail < used_bytes_) {
                std::memmove(payload + pos, payload + tail, used_bytes_ - tail);
            }
            used_bytes_ -= rec_size;
        } else {
            pos += rec_size;
        }
    }
    return commit();
}

bool Preferences::remove(const char *key)
{
    if (!started_ || read_only_ || sector_ == nullptr) {
        return false;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return false;
    }
    uint8_t *payload = sector_ + sizeof(prefs_header_t);
    int off = findRecord(full, (size_t)flen, nullptr, nullptr, nullptr);
    if (off < 0) {
        return false;
    }
    const prefs_rec_hdr_t *rh = reinterpret_cast<const prefs_rec_hdr_t *>(payload + off);
    uint32_t rec_size = (uint32_t)sizeof(prefs_rec_hdr_t) + rh->key_len + rh->val_len;
    uint32_t tail = (uint32_t)off + rec_size;
    if (tail < used_bytes_) {
        std::memmove(payload + off, payload + tail, used_bytes_ - tail);
    }
    used_bytes_ -= rec_size;
    return commit();
}

bool Preferences::isKey(const char *key)
{
    if (!started_ || sector_ == nullptr) {
        return false;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return false;
    }
    return findRecord(full, (size_t)flen, nullptr, nullptr, nullptr) >= 0;
}

size_t Preferences::putString(const char *key, const char *value)
{
    if (value == nullptr) {
        return 0U;
    }
    size_t len = std::strlen(value);
    if (len > 4000U) {
        return 0U;
    }
    return upsertRecord(key, PREFS_TYPE_STRING, value, (uint16_t)len) ? len : 0U;
}

size_t Preferences::putString(const char *key, const String &value)
{
    return putString(key, value.c_str());
}

String Preferences::getString(const char *key, const String &defaultValue)
{
    if (!started_ || sector_ == nullptr) {
        return defaultValue;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return defaultValue;
    }
    uint8_t type = 0U;
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, &type, &val, &vlen) < 0 || type != PREFS_TYPE_STRING) {
        return defaultValue;
    }
    String out;
    out.concat(reinterpret_cast<const char *>(val), vlen);
    return out;
}

size_t Preferences::getString(const char *key, char *value, size_t maxLen)
{
    if (!started_ || sector_ == nullptr || value == nullptr || maxLen == 0U) {
        return 0U;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        value[0] = '\0';
        return 0U;
    }
    uint8_t type = 0U;
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, &type, &val, &vlen) < 0 || type != PREFS_TYPE_STRING) {
        value[0] = '\0';
        return 0U;
    }
    size_t take = (vlen < maxLen - 1U) ? vlen : (maxLen - 1U);
    if (take > 0U) {
        std::memcpy(value, val, take);
    }
    value[take] = '\0';
    return take;
}

size_t Preferences::putUInt(const char *key, uint32_t value)
{
    return upsertRecord(key, PREFS_TYPE_UINT32, &value, sizeof(value)) ? sizeof(value) : 0U;
}

uint32_t Preferences::getUInt(const char *key, uint32_t defaultValue)
{
    uint32_t out = defaultValue;
    if (!started_ || sector_ == nullptr) {
        return defaultValue;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return defaultValue;
    }
    uint8_t type = 0U;
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, &type, &val, &vlen) < 0 ||
        type != PREFS_TYPE_UINT32 || vlen != sizeof(out)) {
        return defaultValue;
    }
    std::memcpy(&out, val, sizeof(out));
    return out;
}

size_t Preferences::putInt(const char *key, int32_t value)
{
    return upsertRecord(key, PREFS_TYPE_INT32, &value, sizeof(value)) ? sizeof(value) : 0U;
}

int32_t Preferences::getInt(const char *key, int32_t defaultValue)
{
    int32_t out = defaultValue;
    if (!started_ || sector_ == nullptr) {
        return defaultValue;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return defaultValue;
    }
    uint8_t type = 0U;
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, &type, &val, &vlen) < 0 ||
        type != PREFS_TYPE_INT32 || vlen != sizeof(out)) {
        return defaultValue;
    }
    std::memcpy(&out, val, sizeof(out));
    return out;
}

size_t Preferences::putBool(const char *key, bool value)
{
    uint8_t b = value ? 1U : 0U;
    return upsertRecord(key, PREFS_TYPE_BOOL, &b, sizeof(b)) ? sizeof(b) : 0U;
}

bool Preferences::getBool(const char *key, bool defaultValue)
{
    if (!started_ || sector_ == nullptr) {
        return defaultValue;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return defaultValue;
    }
    uint8_t type = 0U;
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, &type, &val, &vlen) < 0 ||
        type != PREFS_TYPE_BOOL || vlen != 1U) {
        return defaultValue;
    }
    return val[0] != 0U;
}

size_t Preferences::putBytes(const char *key, const void *value, size_t len)
{
    if (value == nullptr || len > 4000U) {
        return 0U;
    }
    return upsertRecord(key, PREFS_TYPE_BYTES, value, (uint16_t)len) ? len : 0U;
}

size_t Preferences::getBytesLength(const char *key)
{
    if (!started_ || sector_ == nullptr) {
        return 0U;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return 0U;
    }
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, nullptr, &val, &vlen) < 0) {
        return 0U;
    }
    return vlen;
}

size_t Preferences::getBytes(const char *key, void *buf, size_t maxLen)
{
    if (!started_ || sector_ == nullptr || buf == nullptr || maxLen == 0U) {
        return 0U;
    }
    char full[48];
    int flen = buildFullKey(key, full, sizeof(full));
    if (flen <= 0) {
        return 0U;
    }
    const uint8_t *val = nullptr;
    uint16_t vlen = 0U;
    if (findRecord(full, (size_t)flen, nullptr, &val, &vlen) < 0) {
        return 0U;
    }
    size_t take = (vlen < maxLen) ? vlen : maxLen;
    if (take > 0U) {
        std::memcpy(buf, val, take);
    }
    return take;
}
