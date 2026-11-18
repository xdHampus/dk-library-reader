// Internal: SHA-256 and HMAC-SHA-256 (FIPS 180-4, RFC 2104), for keyed
// identifiers only. Not constant-time; not for anything secret-dependent
// beyond that.
#pragma once
#include <string>

namespace biblo::detail {

std::string sha256(const std::string& data);                              // 32 raw bytes
std::string hmacSha256(const std::string& key, const std::string& data);  // 32 raw bytes
std::string toHex(const std::string& bytes);

}  // namespace biblo::detail
