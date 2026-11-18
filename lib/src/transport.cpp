// One API exchange: the app's headers, mock snapshots, the response cache,
// tokens, and HTTP outcomes mapped to Result codes.
#include "appid.h"
#include "impl.h"
#include "normalize.h"

namespace biblo::detail {

namespace {

bool isAccountPath(const std::string& path) {
    return path.rfind("v1/user/", 0) == 0 || path.find("/account") != std::string::npos;
}

}  // namespace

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
    if (needsAuth) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see this");
        Result fresh = refreshIfNeeded();
        if (!fresh.ok) return fresh;
        req.headers["Authorization"] = "Bearer " + str(session, "accessToken");
    }
    std::string key = Mock::fileName(req);
    if (anonymousGet) {
        auto it = cache.find(key);
        if (it != cache.end() && now() - it->second.at < 600) {
            r.status = 200;
            r.body = it->second.body;
            return toResult(r, raw);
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
    if (anonymousGet && res.ok && r.status == 200) {  // never cache an unreadable answer
        remember(key, r.body);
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
            it = t - it->second.at >= 600 ? cache.erase(it) : std::next(it);
        while (cache.size() >= kCacheMax) {
            auto oldest = cache.begin();
            for (auto it = cache.begin(); it != cache.end(); ++it)
                if (it->second.at < oldest->second.at) oldest = it;
            cache.erase(oldest);
        }
    }
    cache[key] = {now(), body};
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
