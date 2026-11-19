// Internal: one HTTP exchange, and the hook that lets the mock backend answer
// instead of the network.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace biblo::detail {

struct HttpRequest {
    std::string method = "GET";  // GET, POST, PUT, PATCH, DELETE
    std::string path;            // relative to the base URL, e.g. "v1/agencies"
    std::vector<std::pair<std::string, std::string>> query;
    std::map<std::string, std::string> headers;
    std::string body;            // already encoded
    std::string contentType;     // "" when there is no body
    bool followRedirects = true;
    std::pair<std::string, std::string> basicAuth;  // user, password; empty user: none
};

struct HttpResponse {
    long status = 0;             // 0: never reached the server
    std::string body;
    std::string error;           // transport error, when status == 0
};

struct HttpOptions {
    std::string baseUrl;
    std::string caBundle;
    std::string userAgent;
    long timeoutMs = 30000;
};

HttpResponse send(const HttpOptions& opt, const HttpRequest& req);
// What a Client sends requests through: send() in production, a fake in tests.
using Transport = std::function<HttpResponse(const HttpRequest&)>;
// Byte progress of a download: total is -1 until the server states it.
// Returning false cancels the transfer.
using Progress = std::function<bool(int64_t done, int64_t total)>;
// What download() returns when `progress` cancelled it.
inline constexpr const char* kCancelled = "cancelled";
// GET an absolute URL (no API headers) into `body`. "" on success, else the
// error (kCancelled if `progress` returned false).
std::string download(const HttpOptions& opt, const std::string& url, std::string& body,
                     const Progress& progress = {});

// Bounded download of a protected archive without following redirects.
std::string downloadInMemory(const HttpOptions&, const std::string& url, size_t limit, std::string& bytes,
                             const Progress& progress);

// Runs `tasks` side by side on a few long-lived worker threads (each with
// its own connections) and returns when all have finished. A task's
// exception is rethrown here.
void parallel(const std::vector<std::function<void()>>& tasks);
// Queues `task` on separate background workers and returns at once.
void background(std::function<void()> task);

std::string urlEncode(const std::string& s);
// %XX and '+' decoding; a malformed escape is kept literally.
std::string percentDecode(const std::string& s);
// "a=1&b=x%20y" -> {{"a","1"},{"b","x y"}}, decoded.
std::vector<std::pair<std::string, std::string>> parseQuery(const std::string& queryString);
// One decoded value from a URL's query string ("" when absent).
std::string queryValue(const std::string& url, const std::string& key);
std::string formEncode(const std::vector<std::pair<std::string, std::string>>& fields);

}  // namespace biblo::detail
