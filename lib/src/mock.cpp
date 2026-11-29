#include "mock.h"
#include "impl.h"
#include "normalize.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <vector>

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

std::string safeFileName(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= 100) break;
        bool ok = std::isalnum(c) || c == '.' || c == '_' || c == '-';
        out.push_back(ok ? static_cast<char>(c) : '_');
    }
    while (!out.empty() && out[0] == '.') out.erase(0, 1);
    if (out.find_first_not_of("_.") == std::string::npos) return "";
    return out;
}

bool fileExists(const std::string& path) {
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

static void makeDirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            std::string p = path.substr(0, i);
            ::mkdir(p.c_str(), 0700);
        }
    }
}

bool ensurePrivateDir(const std::string& path) {
    makeDirs(path);
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0) return false;
    return S_ISDIR(st.st_mode) && st.st_uid == ::getuid();
}

FileStamp fileStamp(const std::string& path) {
    struct stat st{};
    FileStamp f;
    if (::stat(path.c_str(), &st) != 0) return f;
    f.mtimeNs = static_cast<long long>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
    f.size = static_cast<long long>(st.st_size);
    f.inode = static_cast<long long>(st.st_ino);
    return f;
}

FileLock::FileLock(const std::string& path) {
    if (path.empty()) return;
    auto slash = path.rfind('/');
    if (slash != std::string::npos) makeDirs(path.substr(0, slash));
    fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd_ < 0) return;
    while (::flock(fd_, LOCK_EX) != 0 && errno == EINTR) {}
}

FileLock::~FileLock() {
    if (fd_ >= 0) ::close(fd_);  // releases the lock
}

bool writeFileAtomic(const std::string& path, const std::string& data, bool privateMode) {
    auto slash = path.rfind('/');
    std::string dir = slash == std::string::npos ? "." : path.substr(0, slash);
    if (slash != std::string::npos) makeDirs(dir);
    // A unique temporary beside the target: created 0600 by mkstemp, so a
    // private file is never readable by others, even for a moment; a
    // public one is widened to what the umask allows before the rename.
    std::string tmpl = path + ".XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    int fd = ::mkstemp(buf.data());
    if (fd < 0) return false;
    std::string tmp(buf.data());
    if (!privateMode) {
        mode_t mask = ::umask(0);
        ::umask(mask);
        ::fchmod(fd, 0666 & ~mask);
    }
    const char* p = data.data();
    size_t left = data.size();
    bool ok = true;
    while (left > 0) {
        ssize_t n = ::write(fd, p, left);
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        p += n;
        left -= static_cast<size_t>(n);
    }
    if (ok && ::fsync(fd) != 0) ok = false;
    if (::close(fd) != 0) ok = false;
    if (ok && std::rename(tmp.c_str(), path.c_str()) == 0) return true;
    ::unlink(tmp.c_str());
    return false;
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
    // Without a state directory, keep the outgoing patron's state in memory
    // so switching back finds it unchanged.
    if (loaded_ && stateDir_.empty()) memory_[accountId_] = account_;
    accountId_ = accountId;
    seed_ = seed;
    loaded_ = false;
}

std::string Mock::statePath() const {
    if (stateDir_.empty()) return "";
    return stateDir_ + (accountId_.empty() ? "/mock-account.json" : "/mock-account-" + accountId_ + ".json");
}

namespace {

// The demo patrons' fixtures record their dates as of `recordedAt`. Seeding
// moves every date by whole days since then, so a loan that was due in five
// days still is: screenshots and demos look the same whenever they run.
void shiftDates(json& j, int64_t by) {
    static const char* const kDates[] = {"loanDate", "dueDate", "reservationDate", "availableUntil",
                                         "readyUntil", "expectedDate", "created"};
    if (j.is_array()) {
        for (auto& v : j) shiftDates(v, by);
        return;
    }
    if (!j.is_object()) return;
    for (auto& [key, v] : j.items()) {
        bool date = false;
        for (const char* k : kDates) date |= key == k;
        if (date && v.is_string()) {
            int64_t t = parseTime(v.get<std::string>());
            if (t > 0) v = isoTime(t + by);
        } else {
            shiftDates(v, by);
        }
    }
}

}  // namespace

json& Mock::account() {
    if (!loaded_) {
        loaded_ = true;
        if (stateDir_.empty()) {
            auto it = memory_.find(accountId_);
            if (it != memory_.end()) {
                account_ = it->second;
                return account_;
            }
        }
        std::string s;
        if (!stateDir_.empty()) s = readFile(statePath());
        bool seeded = false;
        if (s.empty() && !mockDir_.empty() && !seed_.empty()) {
            s = readFile(mockDir_ + "/" + seed_);
            seeded = true;
        }
        account_ = json::parse(s.empty() ? "{}" : s, nullptr, false);
        if (account_.is_discarded() || !account_.is_object()) account_ = json::object();
        int64_t recorded = parseTime(str(account_, "recordedAt"));
        if (seeded && recorded > 0) shiftDates(account_, (now() - recorded) / 86400 * 86400);
    }
    return account_;
}

void Mock::save() {
    if (stateDir_.empty()) return;
    writeFileAtomic(statePath(), account_.dump(1) + "\n", true);
}

void Mock::reset() {
    if (!stateDir_.empty()) std::remove(statePath().c_str());
    memory_.erase(accountId_);
    loaded_ = false;
}

}  // namespace biblo::detail
