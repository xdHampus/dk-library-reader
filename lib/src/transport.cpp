// One API exchange: the app's headers, mock snapshots, the response cache,
// tokens, and HTTP outcomes mapped to Result codes.
#include "appid.h"
#include "impl.h"
#include "normalize.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>

#include "mock.h"

namespace biblo::detail {

namespace {

bool isAccountPath(const std::string& path) {
    return path.rfind("v1/user/", 0) == 0 || path.find("/account") != std::string::npos;
}

// Content pages (the front page and its shelves, the categories) are slow
// for the server to build when nobody has asked for them in a while, up to
// seconds each, and change a few times a day. So they are also kept on disk
// and shown from there at once; a copy older than kFresh is fetched again in
// the background, for next time. Other answers (a title's availability,
// search) are never shown old.
bool isContentPath(const std::string& path) { return path.find("/content/") != std::string::npos; }
constexpr int64_t kFresh = 600;            // seconds: as the memory cache
constexpr int64_t kKeep = 7 * 24 * 3600;   // older than this is not shown at all
constexpr size_t kDiskMax = 600;           // files

std::mutex refreshMutex;
std::set<std::string> refreshing;  // disk paths being fetched again

// "<epoch seconds>\n<body>": the time a copy was fetched survives copying.
void writeDiskCopy(const std::string& path, int64_t at, const std::string& body) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    writeFileAtomic(path, std::to_string(at) + "\n" + body);
}

bool readDiskCopy(const std::string& path, std::string& body, int64_t& at) {
    std::string data = readFile(path);
    auto nl = data.find('\n');
    if (nl == std::string::npos) return false;
    try { at = std::stoll(data.substr(0, nl)); } catch (...) { return false; }
    body = data.substr(nl + 1);
    return !body.empty();
}

}  // namespace

std::string ClientImpl::diskCopyPath(const HttpRequest& req, const std::string& key) const {
    if (cfg.stateDir.empty() || req.method != "GET" || !isContentPath(req.path)) return "";
    return cfg.stateDir + "/cache/" + key;
}

// The disk copy of a content page, if there is one young enough to show;
// a stale one is refreshed in the background.
bool ClientImpl::diskCopy(const HttpRequest& req, const std::string& key, std::string& body) {
    std::string path = diskCopyPath(req, key);
    int64_t at = 0;
    if (path.empty() || !readDiskCopy(path, body, at) || now() - at >= kKeep) return false;
    if (now() - at < kFresh) {
        cache[key] = {at, body};
        return true;
    }
    {
        std::lock_guard<std::mutex> lock(refreshMutex);
        if (!refreshing.insert(path).second) return true;
    }
    // Straight to the network, not through `transport`: the client may be
    // gone by the time this runs.
    background([opt = http, req, path] {
        HttpResponse r = send(opt, req);
        if (r.status == 200 && json::accept(r.body)) writeDiskCopy(path, now(), r.body);
        std::lock_guard<std::mutex> lock(refreshMutex);
        refreshing.erase(path);
    });
    return true;
}

// Keeps the disk copies to kDiskMax files, oldest out first. Once per client.
void ClientImpl::pruneDiskCopies() {
    if (cfg.stateDir.empty()) return;
    std::error_code ec;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    for (const auto& e : std::filesystem::directory_iterator(cfg.stateDir + "/cache", ec))
        if (e.is_regular_file(ec)) files.emplace_back(e.last_write_time(ec), e.path());
    if (files.size() <= kDiskMax) return;
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i < files.size() - kDiskMax; ++i) std::filesystem::remove(files[i].second, ec);
}

void splitUrl(const std::string& url, std::string& path, std::vector<std::pair<std::string, std::string>>& query) {
    std::string u = url;
    auto scheme = u.find("://");
    if (scheme != std::string::npos) {
        auto slash = u.find('/', scheme + 3);
        u = slash == std::string::npos ? "" : u.substr(slash);
    }
    while (!u.empty() && u[0] == '/') u.erase(0, 1);
    auto hash = u.find('#');
    if (hash != std::string::npos) u.erase(hash);
    auto q = u.find('?');
    path = u.substr(0, q);
    if (q != std::string::npos) query = parseQuery(u.substr(q + 1));
}

Result ClientImpl::toResult(const HttpResponse& r, json* raw) {
    if (r.status == 0) return Result::fail("network", r.error.empty() ? "Could not reach the library" : r.error);
    json j = json::parse(r.body.empty() ? "{}" : r.body, nullptr, false);
    if (r.status >= 200 && r.status < 300) {
        if (j.is_discarded()) return Result::fail("server", "The library sent an unreadable answer", r.status);
        if (raw) *raw = std::move(j);
        return Result::success(json::object(), r.status);  // operations fill in data
    }
    std::string msg = j.is_object() ? str(j, "message") : "";
    std::string code = r.status == 401 ? "unauthorized"
                     : r.status == 403 ? "forbidden"
                     : r.status == 404 ? "not_found"
                     : r.status == 400 || r.status == 422 ? "rejected"
                     : "server";
    if (msg.empty()) msg = "The library answered with HTTP " + std::to_string(r.status);
    return Result::fail(code, msg, r.status);
}

void ClientImpl::appHeaders(HttpRequest& req) {
    req.headers["x-app"] = kAppHeader;
    req.headers["x-app-type"] = kAppType;
    req.headers["x-installation-id"] = installationId;
    req.headers["x-api-key"] = kApiKey;
}

// mock = "all" never touches the network.
HttpResponse ClientImpl::transmit(const HttpRequest& req) {
    if (mockAll()) return {0, "", "Offline demo mode: " + req.method + " " + req.path + " is not available"};
    return transport(req);
}

// The v1/auth/* client: HTTP Basic with the app's OAuth client.
HttpResponse ClientImpl::sendAuth(HttpRequest& req) {
    authCache.clear();  // signing in or out: nothing recent is anyone's any more
    appHeaders(req);
    req.basicAuth = {kClientId, kClientSecret};
    return transmit(req);
}

// Mock snapshots (mock = "all"), the cache, then the network. `raw` gets
// the parsed body. With needsAuth the active account's token is sent,
// refreshed first when about to expire and once more after a 401.
Result ClientImpl::api(HttpRequest req, json* raw, bool needsAuth) {
    appHeaders(req);
    bool anonymousGet = req.method == "GET" && !needsAuth && !isAccountPath(req.path);
    HttpResponse r;
    if (mockAll()) {
        if (!anonymousGet || !mock.serve(req, r))
            return Result::fail("offline", "Not in the offline sample data: " + req.method + " " + req.path, 404);
        return toResult(r, raw);
    }
    // A change (borrow, renew, ...) may make any recent answer wrong.
    if (req.method != "GET") authCache.clear();
    std::string authKey;
    if (needsAuth) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see this");
        if (req.method == "GET") {
            authKey = str(session, "id") + " " + Mock::fileName(req);
            auto it = authCache.find(authKey);
            if (it != authCache.end() && now() - it->second.at < kAuthFresh) {
                r.status = 200;
                r.body = it->second.body;
                return toResult(r, raw);
            }
        }
        Result fresh = refreshIfNeeded();
        if (!fresh.ok) return fresh;
        req.headers["Authorization"] = "Bearer " + str(session, "accessToken");
    }
    std::string key = Mock::fileName(req);
    if (anonymousGet) {
        auto it = cache.find(key);
        if (it != cache.end() && now() - it->second.at < kFresh) {
            r.status = 200;
            r.body = it->second.body;
            return toResult(r, raw);
        }
        HttpResponse disk{200, "", ""};
        if (diskCopy(req, key, disk.body)) {
            Result res = toResult(disk, raw);
            if (res.ok) return res;
        }
    }
    r = transmit(req);
    if (needsAuth && r.status == 401 && !str(session, "refreshToken").empty()) {
        Result fresh = refresh();
        if (!fresh.ok) return fresh;
        req.headers["Authorization"] = "Bearer " + str(session, "accessToken");
        r = transmit(req);
    }
    Result res = toResult(r, raw);
    if (!authKey.empty() && res.ok && r.status == 200) authCache[authKey] = {now(), r.body};
    if (anonymousGet && res.ok && r.status == 200) {  // never cache an unreadable answer
        remember(key, r.body);
        if (std::string path = diskCopyPath(req, key); !path.empty()) writeDiskCopy(path, now(), r.body);
        if (cfg.record) mock.record(req, r);
    }
    return res;
}

// The anonymous-GET cache: ten minutes, at most kCacheMax entries (expired
// ones go first, then the oldest).
void ClientImpl::remember(const std::string& key, const std::string& body) {
    if (cache.size() >= kCacheMax) {
        int64_t t = now();
        for (auto it = cache.begin(); it != cache.end();)
            it = t - it->second.at >= kFresh ? cache.erase(it) : std::next(it);
        while (cache.size() >= kCacheMax) {
            auto oldest = cache.begin();
            for (auto it = cache.begin(); it != cache.end(); ++it)
                if (it->second.at < oldest->second.at) oldest = it;
            cache.erase(oldest);
        }
    }
    cache[key] = {now(), body};
}

// Fetches the anonymous GETs among `urls` side by side into the cache, so
// the getUrl calls that follow answer from memory. A page's shelves are a
// dozen requests; one after another they took seconds.
void ClientImpl::prefetchUrls(const std::vector<std::string>& urls) { warm({}, urls); }

// What a signed-in screen is about to ask for, side by side: `patron` paths
// as the active account, into authCache; anonymous `catalogue` paths into the
// cache, as prefetchUrls. The calls that follow answer from memory; whatever
// failed here they simply send again.
void ClientImpl::warm(const std::vector<std::string>& patron, const std::vector<std::string>& catalogue) {
    if (mockAll()) return;
    bool live = !mockAccount() && signedIn() && refreshIfNeeded().ok;
    std::string who = str(session, "id"), token = str(session, "accessToken");
    struct Job { HttpRequest req; std::string key; bool patron; HttpResponse resp; };
    std::vector<Job> jobs;
    auto queued = [&](const std::string& key) {
        for (const auto& j : jobs) if (j.key == key) return true;
        return false;
    };
    for (const auto& path : live ? patron : std::vector<std::string>{}) {
        Job j;
        j.req.path = path;
        appHeaders(j.req);
        j.req.headers["Authorization"] = "Bearer " + token;
        j.key = who + " " + Mock::fileName(j.req);
        j.patron = true;
        auto it = authCache.find(j.key);
        if ((it != authCache.end() && now() - it->second.at < kAuthFresh) || queued(j.key)) continue;
        jobs.push_back(std::move(j));
    }
    for (const auto& path : catalogue) {
        Job j;
        splitUrl(path, j.req.path, j.req.query);
        appHeaders(j.req);
        j.key = Mock::fileName(j.req);
        j.patron = false;
        auto it = cache.find(j.key);
        std::string onDisk;
        if ((it != cache.end() && now() - it->second.at < kFresh) || queued(j.key) || diskCopy(j.req, j.key, onDisk))
            continue;
        jobs.push_back(std::move(j));
    }
    std::vector<std::function<void()>> tasks;
    for (auto& j : jobs) tasks.push_back([this, &j] { j.resp = transmit(j.req); });
    parallel(tasks);
    // A token the server no longer takes: refresh once, then those again.
    tasks.clear();
    bool refused = false;
    for (const auto& j : jobs) refused |= j.patron && j.resp.status == 401;
    if (refused && !str(session, "refreshToken").empty() && refresh().ok) {
        for (auto& j : jobs) {
            if (!j.patron || j.resp.status != 401) continue;
            j.req.headers["Authorization"] = "Bearer " + str(session, "accessToken");
            tasks.push_back([this, &j] { j.resp = transmit(j.req); });
        }
        parallel(tasks);
    }
    for (auto& j : jobs) {
        if (j.resp.status != 200 || !toResult(j.resp, nullptr).ok) continue;
        if (j.patron) {
            authCache[j.key] = {now(), j.resp.body};
            continue;
        }
        remember(j.key, j.resp.body);
        if (std::string path = diskCopyPath(j.req, j.key); !path.empty()) writeDiskCopy(path, now(), j.resp.body);
        if (cfg.record) mock.record(j.req, j.resp);
    }
}

std::vector<std::string> ClientImpl::patronPaths() const {
    return {agencyPath("account"),          agencyPath("account/quotas"), agencyPath("account/loans"),
            agencyPath("account/reservations"), agencyPath("account/fees"),   "v1/user/favorites",
            "v1/user/messages"};
}

Result ClientImpl::get(const std::string& path, std::vector<std::pair<std::string, std::string>> query, json& out,
                       bool needsAuth) {
    HttpRequest req;
    req.path = path;
    req.query = std::move(query);
    return api(req, &out, needsAuth);
}

Result ClientImpl::getUrl(const std::string& url, json& out) {
    HttpRequest req;
    splitUrl(url, req.path, req.query);
    return api(req, &out);
}

}  // namespace biblo::detail
