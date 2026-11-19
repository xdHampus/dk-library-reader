// Internal: one HTTP exchange, and the hook that lets the mock backend answer
// instead of the network.
#pragma once
#include <cstddef>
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
// GET an absolute URL into a file (atomically). Empty string on success, else the error.
std::string download(const HttpOptions& opt, const std::string& url, const std::string& path,
                     bool followRedirects = true, size_t limit = 0);
bool downloadInMemory(const HttpOptions& opt, const std::string& url, size_t limit, std::string& bytes);

std::string urlEncode(const std::string& s);
std::string queryValue(const std::string& url, const std::string& key);
std::string formEncode(const std::vector<std::pair<std::string, std::string>>& fields);

}  // namespace biblo::detail
