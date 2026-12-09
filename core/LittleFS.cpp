#include "LittleFS.h"
#include "norflash_nvs.h"
#include "lfs.h"

#include <cstdlib>
#include <cstring>

LittleFSClass LittleFS;

static lfs_t s_lfs;
static struct lfs_config s_lfs_cfg;
static uint8_t s_lfs_read_buf[256];
static uint8_t s_lfs_prog_buf[256];
static uint8_t s_lfs_lookahead_buf[32];

static int lfs_bd_read(const struct lfs_config *c, lfs_block_t block,
                       lfs_off_t off, void *buffer, lfs_size_t size)
{
    uint32_t addr = (uint32_t)block * c->block_size + (uint32_t)off;
    return (norflash_fs_read(addr, buffer, (size_t)size) == 0) ? LFS_ERR_OK : LFS_ERR_IO;
}

static int lfs_bd_prog(const struct lfs_config *c, lfs_block_t block,
                       lfs_off_t off, const void *buffer, lfs_size_t size)
{
    uint32_t addr = (uint32_t)block * c->block_size + (uint32_t)off;
    return (norflash_fs_write(addr, buffer, (size_t)size) == 0) ? LFS_ERR_OK : LFS_ERR_IO;
}

static int lfs_bd_erase(const struct lfs_config *c, lfs_block_t block)
{
    uint32_t addr = (uint32_t)block * c->block_size;
    return (norflash_fs_erase_sector(addr) == 0) ? LFS_ERR_OK : LFS_ERR_IO;
}

static int lfs_bd_sync(const struct lfs_config *c)
{
    (void)c;
    return LFS_ERR_OK;
}

static void init_lfs_config(void)
{
    std::memset(&s_lfs_cfg, 0, sizeof(s_lfs_cfg));
    s_lfs_cfg.read = lfs_bd_read;
    s_lfs_cfg.prog = lfs_bd_prog;
    s_lfs_cfg.erase = lfs_bd_erase;
    s_lfs_cfg.sync = lfs_bd_sync;

    s_lfs_cfg.read_size = 256U;
    s_lfs_cfg.prog_size = 256U;
    s_lfs_cfg.block_size = NORFLASH_FS_SECTOR_SIZE;
    s_lfs_cfg.block_count = NORFLASH_FS_SIZE / NORFLASH_FS_SECTOR_SIZE;
    s_lfs_cfg.cache_size = 256U;
    s_lfs_cfg.lookahead_size = sizeof(s_lfs_lookahead_buf);
    s_lfs_cfg.block_cycles = 500;

    s_lfs_cfg.read_buffer = s_lfs_read_buf;
    s_lfs_cfg.prog_buffer = s_lfs_prog_buf;
    s_lfs_cfg.lookahead_buffer = s_lfs_lookahead_buf;
}

/* ---- File implementation ---- */

File::~File()
{
    close();
}

File::File(File &&other) noexcept
    : lfs_(other.lfs_), file_(other.file_), path_(other.path_), open_(other.open_)
{
    other.lfs_ = nullptr;
    other.file_ = nullptr;
    other.path_.clear();
    other.open_ = false;
}

File &File::operator=(File &&other) noexcept
{
    if (this != &other) {
        close();
        lfs_ = other.lfs_;
        file_ = other.file_;
        path_ = other.path_;
        open_ = other.open_;
        other.lfs_ = nullptr;
        other.file_ = nullptr;
        other.path_.clear();
        other.open_ = false;
    }
    return *this;
}

void File::close(void)
{
    if (open_ && lfs_ != nullptr && file_ != nullptr) {
        (void)lfs_file_close(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    }
    if (file_ != nullptr) {
        std::free(file_);
        file_ = nullptr;
    }
    lfs_ = nullptr;
    open_ = false;
}

size_t File::write(uint8_t b)
{
    return write(&b, 1U);
}

size_t File::write(const uint8_t *buf, size_t size)
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr || buf == nullptr || size == 0U) {
        return 0U;
    }
    lfs_ssize_t n = lfs_file_write(static_cast<lfs_t *>(lfs_),
                                   static_cast<lfs_file_t *>(file_),
                                   buf, (lfs_size_t)size);
    return (n > 0) ? (size_t)n : 0U;
}

int File::available(void)
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr) {
        return 0;
    }
    lfs_soff_t sz = lfs_file_size(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    lfs_soff_t pos = lfs_file_tell(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    if (sz < 0 || pos < 0 || pos >= sz) {
        return 0;
    }
    return (int)(sz - pos);
}

size_t File::read(uint8_t *buf, size_t size)
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr || buf == nullptr || size == 0U) {
        return 0U;
    }
    lfs_ssize_t n = lfs_file_read(static_cast<lfs_t *>(lfs_),
                                  static_cast<lfs_file_t *>(file_),
                                  buf, (lfs_size_t)size);
    return (n > 0) ? (size_t)n : 0U;
}

int File::read(void)
{
    uint8_t b = 0U;
    return (read(&b, 1U) == 1U) ? (int)b : -1;
}

int File::peek(void)
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr) {
        return -1;
    }
    lfs_soff_t pos = lfs_file_tell(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    if (pos < 0) {
        return -1;
    }
    int c = read();
    if (c >= 0) {
        (void)lfs_file_seek(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_),
                            pos, LFS_SEEK_SET);
    }
    return c;
}

void File::flush(void)
{
    if (open_ && lfs_ != nullptr && file_ != nullptr) {
        (void)lfs_file_sync(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    }
}

bool File::seek(uint32_t pos, SeekMode mode)
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr) {
        return false;
    }
    int whence = LFS_SEEK_SET;
    if (mode == SeekCur) whence = LFS_SEEK_CUR;
    else if (mode == SeekEnd) whence = LFS_SEEK_END;
    return lfs_file_seek(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_),
                         (lfs_soff_t)pos, whence) >= 0;
}

size_t File::position(void) const
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr) {
        return 0U;
    }
    lfs_soff_t p = lfs_file_tell(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    return (p > 0) ? (size_t)p : 0U;
}

size_t File::size(void) const
{
    if (!open_ || lfs_ == nullptr || file_ == nullptr) {
        return 0U;
    }
    lfs_soff_t sz = lfs_file_size(static_cast<lfs_t *>(lfs_), static_cast<lfs_file_t *>(file_));
    return (sz > 0) ? (size_t)sz : 0U;
}

/* ---- LittleFSClass implementation ---- */

bool LittleFSClass::begin(bool formatOnFail)
{
    if (mounted_) {
        return true;
    }
    init_lfs_config();
    int err = lfs_mount(&s_lfs, &s_lfs_cfg);
    if (err != LFS_ERR_OK && formatOnFail) {
        if (lfs_format(&s_lfs, &s_lfs_cfg) == LFS_ERR_OK) {
            err = lfs_mount(&s_lfs, &s_lfs_cfg);
        }
    }
    mounted_ = (err == LFS_ERR_OK);
    return mounted_;
}

void LittleFSClass::end(void)
{
    if (!mounted_) {
        return;
    }
    (void)lfs_unmount(&s_lfs);
    mounted_ = false;
}

bool LittleFSClass::format(void)
{
    if (mounted_) {
        (void)lfs_unmount(&s_lfs);
        mounted_ = false;
    }
    init_lfs_config();
    if (lfs_format(&s_lfs, &s_lfs_cfg) != LFS_ERR_OK) {
        return false;
    }
    mounted_ = (lfs_mount(&s_lfs, &s_lfs_cfg) == LFS_ERR_OK);
    return mounted_;
}

static int parse_open_flags(const char *mode)
{
    if (mode == nullptr || mode[0] == '\0') {
        return LFS_O_RDONLY;
    }
    bool plus = (std::strchr(mode, '+') != nullptr);
    switch (mode[0]) {
    case 'w':
        return (plus ? LFS_O_RDWR : LFS_O_WRONLY) | LFS_O_CREAT | LFS_O_TRUNC;
    case 'a':
        return (plus ? LFS_O_RDWR : LFS_O_WRONLY) | LFS_O_CREAT | LFS_O_APPEND;
    case 'r':
    default:
        return plus ? LFS_O_RDWR : LFS_O_RDONLY;
    }
}

File LittleFSClass::open(const char *path, const char *mode)
{
    File f;
    if (!mounted_ || path == nullptr || path[0] == '\0') {
        return f;
    }

    lfs_file_t *lf = static_cast<lfs_file_t *>(std::malloc(sizeof(lfs_file_t)));
    if (lf == nullptr) {
        return f;
    }
    std::memset(lf, 0, sizeof(lfs_file_t));

    int flags = parse_open_flags(mode);
    if (lfs_file_open(&s_lfs, lf, path, flags) != LFS_ERR_OK) {
        std::free(lf);
        return f;
    }

    f.lfs_ = &s_lfs;
    f.file_ = lf;
    f.path_ = path;
    f.open_ = true;
    return f;
}

bool LittleFSClass::exists(const char *path)
{
    if (!mounted_ || path == nullptr) {
        return false;
    }
    struct lfs_info info;
    return lfs_stat(&s_lfs, path, &info) == LFS_ERR_OK;
}

bool LittleFSClass::remove(const char *path)
{
    if (!mounted_ || path == nullptr) {
        return false;
    }
    return lfs_remove(&s_lfs, path) == LFS_ERR_OK;
}

bool LittleFSClass::rename(const char *pathFrom, const char *pathTo)
{
    if (!mounted_ || pathFrom == nullptr || pathTo == nullptr) {
        return false;
    }
    return lfs_rename(&s_lfs, pathFrom, pathTo) == LFS_ERR_OK;
}

bool LittleFSClass::mkdir(const char *path)
{
    if (!mounted_ || path == nullptr) {
        return false;
    }
    return lfs_mkdir(&s_lfs, path) == LFS_ERR_OK;
}

bool LittleFSClass::rmdir(const char *path)
{
    return remove(path);
}

size_t LittleFSClass::totalBytes(void) const
{
    return (size_t)NORFLASH_FS_SIZE;
}

size_t LittleFSClass::usedBytes(void) const
{
    if (!mounted_) {
        return 0U;
    }
    lfs_ssize_t blocks = lfs_fs_size(&s_lfs);
    if (blocks < 0) {
        return 0U;
    }
    return (size_t)blocks * (size_t)NORFLASH_FS_SECTOR_SIZE;
}
