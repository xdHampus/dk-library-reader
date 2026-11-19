#pragma once

#include <cstdint>
#include <string>

namespace biblo::detail {

inline constexpr auto maxLoanArchiveBytes = 32u * 1024 * 1024;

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
void clearOfflineCache(const std::string& dir);

}  // namespace biblo::detail
