#include "loan_cache.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

namespace biblo::detail {
namespace {

constexpr size_t nonceSize = 12, tagSize = 16;
constexpr char magic[] = "BBC1", offlineMagic[] = "BBO2";
constexpr size_t maxOfflineMetadata = 8192;
constexpr size_t magicSize = sizeof magic - 1, prefixSize = magicSize + nonceSize;

std::string cachePath(const std::string& stateDir, bool offline = false) {
    return stateDir + (offline ? "/offline-loan-cache" : "/protected-loan-cache");
}

struct Fd {
    int number;
    ~Fd() { if (number >= 0) close(number); }
};

bool transfer(int fd, char* bytes, size_t remaining, bool writing) {
    while (remaining) {
        const auto count = writing ? write(fd, bytes, remaining) : read(fd, bytes, remaining);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        bytes += count;
        remaining -= count;
    }
    return true;
}

struct CacheKey {
    unsigned char bytes[32]{};
    ~CacheKey() { OPENSSL_cleanse(bytes, sizeof bytes); }
    bool derive(const std::string& key, const std::string& binding, bool offline) {
        if (offline && key.size() != sizeof bytes) return false;
        if (key.size() != 16 && key.size() != 24 && key.size() != 32) return false;
        const auto message = std::string(offline ? "Biblo offline loan v2\n" : "Biblo local protected loan cache v1\n") + binding;
        unsigned size = 0;
        return HMAC(EVP_sha256(), key.data(), key.size(),
                    reinterpret_cast<const unsigned char*>(message.data()), message.size(), bytes, &size)
               && size == sizeof bytes;
    }
};

using Context = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

}  // namespace

static std::string readCache(const std::string& stateDir, const std::string& binding, const std::string& bookKey,
                             std::int64_t now, bool offline) {
    if (stateDir.empty()) return {};
    Fd file{open(cachePath(stateDir, offline).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    struct stat info{};
    if (file.number < 0 || fstat(file.number, &info) || !S_ISREG(info.st_mode) || (!offline && info.st_mtime <= now) ||
        info.st_size <= static_cast<off_t>(prefixSize + tagSize) ||
        info.st_size > static_cast<off_t>(maxLoanArchiveBytes + (offline ? maxOfflineMetadata : 0) + prefixSize + tagSize)) return {};
    std::string sealed(info.st_size, '\0');
    if (!transfer(file.number, sealed.data(), sealed.size(), false) || sealed.compare(0, magicSize, offline ? offlineMagic : magic) != 0)
        return {};

    CacheKey key;
    Context ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    const auto size = sealed.size() - prefixSize - tagSize;
    std::string archive(size + 16, '\0');
    const auto* nonce = reinterpret_cast<const unsigned char*>(sealed.data() + magicSize);
    const auto* ciphertext = reinterpret_cast<const unsigned char*>(sealed.data() + prefixSize);
    auto* clear = reinterpret_cast<unsigned char*>(archive.data());
    int count = 0, tail = 0;
    if (!ctx || !key.derive(bookKey, binding, offline) ||
        !EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.bytes, nonce) ||
        !EVP_DecryptUpdate(ctx.get(), clear, &count, ciphertext, size) ||
        !EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, tagSize, sealed.data() + prefixSize + size) ||
        !EVP_DecryptFinal_ex(ctx.get(), clear + count, &tail) || static_cast<size_t>(count + tail) != size) {
        OPENSSL_cleanse(archive.data(), archive.size());
        return {};
    }
    archive.resize(size);
    return archive;
}

static bool saveCache(const std::string& stateDir, const std::string& binding, const std::string& bookKey,
                      const std::string& archive, std::int64_t expires, bool offline) {
    if (stateDir.empty() || archive.empty() || archive.size() > maxLoanArchiveBytes + (offline ? maxOfflineMetadata : 0)) return false;
    CacheKey key;
    Context ctx(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    std::string sealed(offline ? offlineMagic : magic);
    sealed.resize(prefixSize + archive.size() + tagSize);
    auto* nonce = reinterpret_cast<unsigned char*>(sealed.data() + magicSize);
    auto* ciphertext = reinterpret_cast<unsigned char*>(sealed.data() + prefixSize);
    int count = 0, tail = 0;
    if (!ctx || RAND_bytes(nonce, nonceSize) != 1 || !key.derive(bookKey, binding, offline) ||
        !EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, key.bytes, nonce) ||
        !EVP_EncryptUpdate(ctx.get(), ciphertext, &count,
                           reinterpret_cast<const unsigned char*>(archive.data()), archive.size()) ||
        !EVP_EncryptFinal_ex(ctx.get(), ciphertext + count, &tail) ||
        static_cast<size_t>(count + tail) != archive.size() ||
        !EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, tagSize, ciphertext + archive.size()))
        return false;
    std::error_code error;
    std::filesystem::create_directories(stateDir, error);
    if (error) return false;
    const auto destination = cachePath(stateDir, offline);
    auto temporary = stateDir + "/.protected-loan-XXXXXX";
    Fd file{mkostemp(temporary.data(), O_CLOEXEC)};
    if (file.number < 0) return false;
    const timespec times[2]{{0, UTIME_OMIT}, {static_cast<time_t>(expires), 0}};
    const bool written = transfer(file.number, sealed.data(), sealed.size(), true) &&
                         (offline || futimens(file.number, times) == 0) && fsync(file.number) == 0 &&
                         rename(temporary.c_str(), destination.c_str()) == 0;
    if (!written) unlink(temporary.c_str());
    return written;
}

static std::string hashedDirectory(const std::string& root, const std::string& id, const char* prefix) {
    if (root.empty() || id.empty()) return {};
    unsigned char digest[SHA256_DIGEST_LENGTH];
    if (!SHA256(reinterpret_cast<const unsigned char*>(id.data()), id.size(), digest)) return {};
    std::string dir = root + "/" + prefix;
    constexpr char hex[] = "0123456789abcdef";
    for (auto byte : digest) {
        dir += hex[byte >> 4];
        dir += hex[byte & 15];
    }
    return dir;
}

std::string loanAccountDirectory(const std::string& root, const std::string& account) {
    return hashedDirectory(root, account, "account-");
}

std::string offlineLoanDirectory(const std::string& accountDir, const std::string& loanId) {
    return hashedDirectory(accountDir, loanId, "loan-");
}

std::vector<std::string> offlineLoanDirectories(const std::string& accountDir) {
    std::vector<std::string> dirs;
    if (accountDir.empty()) return dirs;
    std::error_code error;
    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator it(accountDir, error); !error && it != end; it.increment(error)) {
        const auto name = it->path().filename().string();
        if (name.size() == 69 && name.compare(0, 5, "loan-") == 0 &&
            name.find_first_not_of("0123456789abcdef", 5) == std::string::npos &&
            std::filesystem::is_directory(it->symlink_status(error)) && hasOfflineCache(it->path().string()))
            dirs.push_back(it->path().string());
    }
    return dirs;
}

std::string offlineAccountKey(const std::string& dir, bool create) {
    if (dir.empty()) return {};
    const auto path = dir + "/offline-key";
    {
        Fd file{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
        if (file.number >= 0) {
            struct stat info{};
            std::string key(32, '\0');
            if (!fstat(file.number, &info) && S_ISREG(info.st_mode) && info.st_size == 32 &&
                transfer(file.number, key.data(), key.size(), false)) return key;
            OPENSSL_cleanse(key.data(), key.size());
            return {};
        }
        if (errno != ENOENT || !create) return {};
    }
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error) return {};
    Fd file{open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600)};
    if (file.number < 0) return {};
    std::string key(32, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(key.data()), key.size()) == 1 &&
        transfer(file.number, key.data(), key.size(), true) && fsync(file.number) == 0) return key;
    unlink(path.c_str());
    OPENSSL_cleanse(key.data(), key.size());
    return {};
}

void clearOfflineKey(const std::string& dir) {
    if (!dir.empty()) unlink((dir + "/offline-key").c_str());
}

std::string readLoanCache(const std::string& stateDir, const std::string& binding, const std::string& bookKey,
                          std::int64_t now) {
    return readCache(stateDir, binding, bookKey, now, false);
}

bool saveLoanCache(const std::string& stateDir, const std::string& binding, const std::string& bookKey,
                   const std::string& archive, std::int64_t expires) {
    return saveCache(stateDir, binding, bookKey, archive, expires, false);
}

bool hasOfflineCache(const std::string& dir) {
    struct stat info{};
    return !dir.empty() && lstat(cachePath(dir, true).c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

std::string readOfflineCache(const std::string& dir, const std::string& accountKey) {
    return readCache(dir, {}, accountKey, 0, true);
}

bool saveOfflineCache(const std::string& dir, const std::string& accountKey, const std::string& payload) {
    return saveCache(dir, {}, accountKey, payload, 0, true);
}

bool clearOfflineCache(const std::string& dir) {
    return !dir.empty() && (unlink(cachePath(dir, true).c_str()) == 0 || errno == ENOENT);
}

bool migrateOfflineCache(const std::string& from, const std::string& to) {
    if (from.empty() || to.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(to, error);
    if (error) return false;
    // A hard link avoids replacing an entry saved by another process.
    const auto source = cachePath(from, true);
    if (link(source.c_str(), cachePath(to, true).c_str()) == 0) return clearOfflineCache(from);
    // Kobo's FAT partition has no hard links.
    if (hasOfflineCache(to)) return clearOfflineCache(from);
    return rename(source.c_str(), cachePath(to, true).c_str()) == 0;
}

OfflineCacheStage::OfflineCacheStage(const std::string& root) {
    if (root.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error) return;
    auto path = root + "/.offline-stage-XXXXXX";
    if (mkdtemp(path.data())) dir_ = std::move(path);
}

OfflineCacheStage::~OfflineCacheStage() {
    if (dir_.empty()) return;
    clearOfflineCache(dir_);
    rmdir(dir_.c_str());
}

bool OfflineCacheStage::publish(const std::string& to) const {
    if (dir_.empty() || to.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(to, error);
    return !error && rename(cachePath(dir_, true).c_str(), cachePath(to, true).c_str()) == 0;
}

void pruneLoanCache(const std::string& stateDir, std::int64_t now) {
    if (stateDir.empty()) return;
    const auto path = cachePath(stateDir);
    struct stat info{};
    if (lstat(path.c_str(), &info) == 0 && (!S_ISREG(info.st_mode) || info.st_mtime <= now))
        unlink(path.c_str());
}

void clearLoanCache(const std::string& stateDir) {
    if (!stateDir.empty()) unlink(cachePath(stateDir).c_str());
}

}  // namespace biblo::detail
