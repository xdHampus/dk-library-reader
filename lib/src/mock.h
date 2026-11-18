// Internal: the mock backend.
//
// Two halves:
//   * Snapshots: recorded responses of the anonymous (catalogue) endpoints,
//     one file per request under <mockDir>/api/. `biblo-cli --record` writes
//     them from the live API; mock="all" serves them back.
//   * Account: a fake signed-in patron whose loans, reservations and
//     favourites live in <stateDir>/mock-account.json, seeded from
//     <mockDir>/account.json. It answers in the API's own DTO shapes, so the
//     normalizers run exactly as they do against the real server.
#pragma once
#include <string>

#include "biblo/biblo.h"
#include "http.h"

namespace biblo::detail {

class Mock {
public:
    Mock(std::string mockDir, std::string stateDir);

    // Snapshot lookup; false when no recording exists for this request.
    bool serve(const HttpRequest& req, HttpResponse& resp) const;
    void record(const HttpRequest& req, const HttpResponse& resp) const;
    static std::string fileName(const HttpRequest& req);

    // Account state, persisted after each change. use() picks which demo
    // patron the calls below act on; `seed` is the fixture it starts from.
    void use(const std::string& accountId, const std::string& seed);
    json& account();
    void save();
    void reset();

    const std::string& dir() const { return mockDir_; }

private:
    std::string mockDir_;
    std::string stateDir_;
    std::string accountId_;
    std::string seed_ = "account.json";
    json account_;
    bool loaded_ = false;
    std::string statePath() const;
};

std::string readFile(const std::string& path);
bool writeFileAtomic(const std::string& path, const std::string& data, bool privateMode = false);

}  // namespace biblo::detail
