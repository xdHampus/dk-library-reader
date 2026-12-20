#pragma once

#include "biblo/biblo.h"
#include "http.h"
#include <memory>

namespace biblo::detail {

struct OfflineLoan {
    json metadata;
    std::string archive, key, iv, binding;
    ~OfflineLoan();
};

std::unique_ptr<OfflineLoan> loadOfflineLoan(const std::string& dir, const std::string& accountKey);
bool offlineLoanUsable(const json& metadata, int64_t now);

class LoanReader {
public:
    static std::unique_ptr<LoanReader> open(std::string archive, std::string key, std::string iv);
    ~LoanReader();
    size_t sections() const;
    Result section(size_t index);
    const std::string& packagePath() const;
    bool resource(const std::string& path, std::string& bytes, std::string& mediaType);
    bool renderEpub(std::string& bytes, bool flowFixedLayout = false);
    bool saveOffline(const std::string& dir, const std::string& accountKey, const json& metadata) const;
    static std::unique_ptr<LoanReader> resumeOffline(OfflineLoan& loan);

private:
    LoanReader();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    friend Result downloadLoanEpub(const HttpOptions&, const std::string&, const std::string&, const json&,
                                   const std::string&, std::unique_ptr<LoanReader>&, OfflineLoan*, const Progress&);
};

// Why the reader service refused, for an error message: the HTTP status and the
// service's own explanation, or the transport error if it never answered.
std::string refusalReason(const HttpResponse& reply);

Result downloadLoanEpub(const HttpOptions& http, const std::string& wdbToken,
                       const std::string& firebaseKey, const json& loan, const std::string& stateDir,
                       std::unique_ptr<LoanReader>& reader, OfflineLoan* retained, const Progress& progress);

}  // namespace biblo::detail
