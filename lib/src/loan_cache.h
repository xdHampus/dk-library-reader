#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace biblo::detail {

inline constexpr auto maxLoanArchiveBytes = 64u * 1024 * 1024;

std::string readLoanCache(const std::string& stateDir, const std::string& binding, const std::string& bookKey,
                          std::int64_t now);
bool saveLoanCache(const std::string& stateDir, const std::string& binding, const std::string& bookKey,
                   const std::string& archive, std::int64_t expires);
void pruneLoanCache(const std::string& stateDir, std::int64_t now);
void clearLoanCache(const std::string& stateDir);
std::string loanAccountDirectory(const std::string& root, const std::string& account);
std::string offlineAccountKey(const std::string& dir, bool create);
void clearOfflineKey(const std::string& dir);
bool hasOfflineCache(const std::string& dir);
std::string readOfflineCache(const std::string& dir, const std::string& accountKey);
bool saveOfflineCache(const std::string& dir, const std::string& accountKey, const std::string& payload);
bool clearOfflineCache(const std::string& dir);
std::string offlineLoanDirectory(const std::string& accountDir, const std::string& loanId);
std::vector<std::string> offlineLoanDirectories(const std::string& accountDir);
bool migrateOfflineCache(const std::string& from, const std::string& to);

// Holds an encrypted download on the same filesystem until it can be
// atomically published as a saved loan.
class OfflineCacheStage {
public:
    explicit OfflineCacheStage(const std::string& root);
    ~OfflineCacheStage();
    OfflineCacheStage(const OfflineCacheStage&) = delete;
    OfflineCacheStage& operator=(const OfflineCacheStage&) = delete;

    const std::string& directory() const { return dir_; }
    bool publish(const std::string& to) const;

private:
    std::string dir_;
};

}  // namespace biblo::detail
