// Test helpers: a scripted stand-in for the Biblo API, and temp directories.
#pragma once
#include <unistd.h>

#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "biblo/biblo.h"
#include "../src/client_access.h"
#include "../src/http.h"

namespace fake {

using biblo::json;
using biblo::detail::HttpRequest;
using biblo::detail::HttpResponse;

// A fresh directory, removed with everything in it when the object goes.
struct TempDir {
    std::string path;
    TempDir() {
        std::string tmpl = (std::filesystem::temp_directory_path() / "biblo-test-XXXXXX").string();
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        path = ::mkdtemp(buf.data());
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

inline HttpResponse ok(const json& body) { return {200, body.dump(), ""}; }
inline HttpResponse status(long code, const std::string& body = "") { return {code, body, ""}; }
inline HttpResponse unreachable() { return {0, "", "Could not resolve host"}; }

// Routes "METHOD path" to a handler; anything unrouted answers 404. Every
// request is logged, so a test can assert what was (not) sent.
struct Server {
    std::map<std::string, std::function<HttpResponse(const HttpRequest&)>> routes;
    std::vector<HttpRequest> log;
    std::mutex logMutex;  // a page's shelves arrive side by side

    void on(const std::string& methodPath, std::function<HttpResponse(const HttpRequest&)> h) {
        routes[methodPath] = std::move(h);
    }
    void on(const std::string& methodPath, const json& body) {
        routes[methodPath] = [body](const HttpRequest&) { return ok(body); };
    }
    HttpResponse operator()(const HttpRequest& req) {
        {
            std::lock_guard<std::mutex> lock(logMutex);
            log.push_back(req);
        }
        auto it = routes.find(req.method + " " + req.path);
        if (it == routes.end()) return status(404, R"({"message":"no route"})");
        return it->second(req);
    }
    size_t count(const std::string& methodPath) const {
        size_t n = 0;
        for (const auto& r : log)
            if (r.method + " " + r.path == methodPath) ++n;
        return n;
    }
    void attach(biblo::Client& c) {
        biblo::detail::ClientAccess::setTransport(c, [this](const HttpRequest& r) { return (*this)(r); });
    }
};

inline std::string bearer(const HttpRequest& r) {
    auto it = r.headers.find("Authorization");
    return it == r.headers.end() ? "" : it->second;
}

// Tokens as v1/auth/login and v1/auth/token-refresh answer them.
inline json tokens(const std::string& access, const std::string& refresh, int expiresIn = 3600) {
    return {{"access_token", access}, {"refresh_token", refresh}, {"expires_in", expiresIn}};
}

}  // namespace fake
