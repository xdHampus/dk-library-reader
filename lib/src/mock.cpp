#include "mock.h"

#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace biblo::detail {

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            std::string p = path.substr(0, i);
            ::mkdir(p.c_str(), 0700);
        }
    }
}

bool writeFileAtomic(const std::string& path, const std::string& data, bool privateMode) {
    auto slash = path.rfind('/');
    if (slash != std::string::npos) makeDirs(path.substr(0, slash));
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << data;
        if (!f) return false;
    }
    if (privateMode) ::chmod(tmp.c_str(), 0600);
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

Mock::Mock(std::string mockDir, std::string stateDir)
    : mockDir_(std::move(mockDir)), stateDir_(std::move(stateDir)) {}

// The query is sorted so a recording matches regardless of parameter order.
std::string Mock::fileName(const HttpRequest& req) {
    auto q = req.query;
    std::sort(q.begin(), q.end());
    std::string key = req.method + " " + req.path;
    for (size_t i = 0; i < q.size(); ++i) key += (i ? "&" : "?") + q[i].first + "=" + q[i].second;
    uint32_t h = 2166136261u;  // FNV-1a
    for (unsigned char c : key) { h ^= c; h *= 16777619u; }
    std::string slug;
    for (unsigned char c : req.path.substr(std::min<size_t>(req.path.size(), 3))) {  // drop "v1/"
        slug.push_back(std::isalnum(c) ? static_cast<char>(c) : '_');
        if (slug.size() >= 60) break;
    }
    char hex[9];
    std::snprintf(hex, sizeof hex, "%08x", h);
    return slug + "-" + hex + ".json";
}

bool Mock::serve(const HttpRequest& req, HttpResponse& resp) const {
    if (mockDir_.empty()) return false;
    std::string body = readFile(mockDir_ + "/api/" + fileName(req));
    if (body.empty()) return false;
    resp.status = 200;
    resp.body = std::move(body);
    return true;
}

void Mock::record(const HttpRequest& req, const HttpResponse& resp) const {
    if (mockDir_.empty() || resp.status != 200 || req.method != "GET") return;
    // Pretty-printed so recordings diff readably in git.
    json j = json::parse(resp.body, nullptr, false);
    if (j.is_discarded()) return;
    writeFileAtomic(mockDir_ + "/api/" + fileName(req), j.dump(1) + "\n");
}

void Mock::use(const std::string& accountId, const std::string& seed) {
    if (loaded_ && accountId == accountId_) return;
    accountId_ = accountId;
    seed_ = seed;
    loaded_ = false;
}

std::string Mock::statePath() const {
    if (stateDir_.empty()) return "";
    return stateDir_ + (accountId_.empty() ? "/mock-account.json" : "/mock-account-" + accountId_ + ".json");
}

json& Mock::account() {
    if (!loaded_) {
        loaded_ = true;
        std::string s;
        if (!stateDir_.empty()) s = readFile(statePath());
        if (s.empty() && !mockDir_.empty() && !seed_.empty()) s = readFile(mockDir_ + "/" + seed_);
        account_ = json::parse(s.empty() ? "{}" : s, nullptr, false);
        if (account_.is_discarded() || !account_.is_object()) account_ = json::object();
    }
    return account_;
}

void Mock::save() {
    if (stateDir_.empty()) return;
    writeFileAtomic(statePath(), account_.dump(1) + "\n", true);
}

void Mock::reset() {
    if (!stateDir_.empty()) std::remove(statePath().c_str());
    loaded_ = false;
}

}  // namespace biblo::detail
