#ifndef AC79_CORE_LITTLEFS_H
#define AC79_CORE_LITTLEFS_H

#include "Stream.h"
#include "WString.h"
#include <stddef.h>
#include <stdint.h>

enum SeekMode {
    SeekSet = 0,
    SeekCur = 1,
    SeekEnd = 2,
};

#define FILE_READ   "r"
#define FILE_WRITE  "w"
#define FILE_APPEND "a"

class LittleFSClass;

/**
 * Arduino-compatible File handle backed by BSD-3-Clause LittleFS.
 */
class File : public Stream {
public:
    File() = default;
    ~File();

    File(File &&other) noexcept;
    File &operator=(File &&other) noexcept;
    File(const File &) = delete;
    File &operator=(const File &) = delete;

    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buf, size_t size) override;
    using Print::write;

    int available(void) override;
    int read(void) override;
    size_t read(uint8_t *buf, size_t size);
    int peek(void) override;
    void flush(void) override;

    bool seek(uint32_t pos, SeekMode mode = SeekSet);
    size_t position(void) const;
    size_t size(void) const;
    void close(void);
    const char *name(void) const { return path_.c_str(); }
    explicit operator bool() const { return open_; }

private:
    friend class LittleFSClass;
    void *lfs_ = nullptr;
    void *file_ = nullptr;
    String path_;
    bool open_ = false;
};

/**
 * Safe LittleFS filesystem mounted on 0x780000..0x7F0000 (448 KiB = 112 sectors).
 * Strictly isolated from Bootloader, Bank 1, Bank 2 app, NVS, and key_mac.
 */
class LittleFSClass {
public:
    LittleFSClass() = default;

    bool begin(bool formatOnFail = true);
    void end(void);
    bool format(void);

    File open(const char *path, const char *mode = FILE_READ);
    File open(const String &path, const char *mode = FILE_READ)
    {
        return open(path.c_str(), mode);
    }

    bool exists(const char *path);
    bool exists(const String &path) { return exists(path.c_str()); }
    bool remove(const char *path);
    bool remove(const String &path) { return remove(path.c_str()); }
    bool rename(const char *pathFrom, const char *pathTo);
    bool mkdir(const char *path);
    bool rmdir(const char *path);

    size_t totalBytes(void) const;
    size_t usedBytes(void) const;
    bool isMounted(void) const { return mounted_; }

private:
    bool mounted_ = false;
};

extern LittleFSClass LittleFS;

#endif /* AC79_CORE_LITTLEFS_H */
