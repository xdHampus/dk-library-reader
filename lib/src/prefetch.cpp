// Files fetched in the background: cover images, for a front end that
// cannot download while it draws (KOReader's single Lua thread). The caller
// asks again with the same list until nothing is pending, and draws each
// file as it lands on disk.
#include <filesystem>
#include <map>
#include <mutex>
#include <set>

#include "impl.h"
#include "mock.h"
#include "normalize.h"

namespace biblo::detail {

namespace {

struct Failure {
    int64_t at;
    bool offline;  // never reached the server
};

// Process-wide: a download outlives the call that queued it.
struct Prefetch {
    std::mutex m;
    std::set<std::string> inFlight;           // paths
    std::map<std::string, Failure> failed;    // path -> when, why
};

Prefetch& state() {
    static Prefetch* s = new Prefetch;  // leaked: background downloads may still use it at exit
    return *s;
}

// A failed file is not asked for again this soon.
constexpr int64_t kRetryAfter = 60;

bool exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) && std::filesystem::file_size(path, ec) > 0;
}

}  // namespace

Result prefetchFiles(const HttpOptions& http, const json& files) {
    Prefetch& st = state();
    json done = json::array(), failed = json::array();
    bool offline = false;
    int pending = 0;
    for (const auto& f : files.is_array() ? files : json::array()) {
        std::string url = str(f, "url"), path = str(f, "path");
        // Reported, not skipped: a caller polling until nothing is pending
        // would otherwise wait for it for ever.
        if (url.rfind("https://", 0) != 0 || path.empty() || path[0] != '/') {
            failed.push_back(url);
            continue;
        }
        if (exists(path)) {
            done.push_back(url);
            continue;
        }
        std::lock_guard<std::mutex> lock(st.m);
        if (st.inFlight.count(path)) {
            ++pending;
            continue;
        }
        auto it = st.failed.find(path);
        if (it != st.failed.end()) {
            if (now() - it->second.at < kRetryAfter) {
                failed.push_back(url);
                offline |= it->second.offline;
                continue;
            }
            st.failed.erase(it);
        }
        st.inFlight.insert(path);
        ++pending;
        background([http, url, path] {
            std::string body;
            std::string err = download(http, url, body);
            bool ok = err.empty() && !body.empty();
            if (ok) {
                std::error_code ec;
                std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
                ok = writeFileAtomic(path, body);
            }
            Prefetch& s = state();
            std::lock_guard<std::mutex> lock(s.m);
            s.inFlight.erase(path);
            if (!ok) s.failed[path] = {now(), !err.empty() && err.rfind("HTTP ", 0) != 0};
        });
    }
    return Result::success({{"done", done}, {"pending", pending}, {"failed", failed}, {"offline", offline}});
}

}  // namespace biblo::detail
