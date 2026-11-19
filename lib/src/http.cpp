#include "http.h"

#include <cpr/cpr.h>

#include <cctype>
#include <chrono>
#include <cstdio>

namespace biblo::detail {

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

std::string formEncode(const std::vector<std::pair<std::string, std::string>>& fields) {
    std::string out;
    for (const auto& [k, v] : fields) {
        if (!out.empty()) out.push_back('&');
        out += urlEncode(k) + "=" + urlEncode(v);
    }
    return out;
}

HttpResponse send(const HttpOptions& opt, const HttpRequest& req) {
    std::string url = opt.baseUrl;
    if (!url.empty() && url.back() != '/') url.push_back('/');
    url += req.path;
    if (!req.query.empty()) url += "?" + formEncode(req.query);

    cpr::Session session;
    session.SetUrl(cpr::Url{url});
    session.SetRedirect(cpr::Redirect{req.followRedirects});
    cpr::Header headers{{"Accept", "application/json"}};
    for (const auto& [k, v] : req.headers) headers[k] = v;
    if (!req.contentType.empty()) headers["Content-Type"] = req.contentType;
    if (!opt.userAgent.empty()) headers["User-Agent"] = opt.userAgent;
    session.SetHeader(headers);
    session.SetTimeout(cpr::Timeout{static_cast<int32_t>(opt.timeoutMs)});
    // libcurl has no process-wide CA setting and cpr makes a handle per
    // session, so the bundle goes on every request. Empty keeps the default.
    if (!opt.caBundle.empty()) {
        session.SetSslOptions(cpr::Ssl(cpr::ssl::CaInfo{std::string(opt.caBundle)}));
    }
    if (!req.body.empty()) session.SetBody(cpr::Body{req.body});
    if (!req.basicAuth.first.empty())
        session.SetAuth(cpr::Authentication{req.basicAuth.first, req.basicAuth.second, cpr::AuthMode::BASIC});

    cpr::Response r;
    if (req.method == "GET") r = session.Get();
    else if (req.method == "POST") r = session.Post();
    else if (req.method == "PUT") r = session.Put();
    else if (req.method == "PATCH") r = session.Patch();
    else if (req.method == "DELETE") r = session.Delete();
    else return {0, "", "unsupported method " + req.method};

    HttpResponse out;
    out.status = r.status_code;
    out.body = std::move(r.text);
    if (r.error) out.error = r.error.message;
    return out;
}

std::string download(const HttpOptions& opt, const std::string& url, std::string& body,
                     const Progress& progress) {
    cpr::Session session;
    session.SetUrl(cpr::Url{url});
    session.SetTimeout(cpr::Timeout{60000});
    if (!opt.userAgent.empty()) session.SetHeader(cpr::Header{{"User-Agent", opt.userAgent}});
    if (!opt.caBundle.empty()) session.SetSslOptions(cpr::Ssl(cpr::ssl::CaInfo{std::string(opt.caBundle)}));
    bool cancelled = false;
    if (progress) {
        session.SetProgressCallback(cpr::ProgressCallback{
            [&](cpr::cpr_pf_arg_t total, cpr::cpr_pf_arg_t now, cpr::cpr_pf_arg_t, cpr::cpr_pf_arg_t, intptr_t) {
                if (!progress(static_cast<int64_t>(now), total > 0 ? static_cast<int64_t>(total) : -1))
                    cancelled = true;
                return !cancelled;
            }});
    }
    cpr::Response r = session.Get();
    if (cancelled) return kCancelled;
    if (r.error) return r.error.message;
    if (r.status_code != 200) return "HTTP " + std::to_string(r.status_code);
    body = std::move(r.text);
    return "";
}

bool downloadInMemory(const HttpOptions& opt, const std::string& url, size_t limit, std::string& bytes) {
    cpr::Session session;
    session.SetUrl(cpr::Url{url});
    session.SetRedirect(cpr::Redirect{false});
    // Illustrated books take longer to transfer over e-reader Wi-Fi. Keep a
    // separate limit for connections that stop delivering data.
    session.SetConnectTimeout(cpr::ConnectTimeout{12000});
    session.SetTimeout(cpr::Timeout{300000});
    session.SetLowSpeed(cpr::LowSpeed{1, std::chrono::seconds(30)});
    if (!opt.caBundle.empty()) session.SetSslOptions(cpr::Ssl(cpr::ssl::CaInfo{std::string(opt.caBundle)}));
    bytes.clear();
    const auto reply = session.Download(cpr::WriteCallback{[&](std::string_view chunk, intptr_t) {
        if (chunk.size() > limit - bytes.size()) return false;
        bytes.append(chunk.data(), chunk.size());
        return true;
    }});
    return !reply.error && reply.status_code == 200 && !bytes.empty();
}

static int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string percentDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        int hi = -1, lo = -1;
        if (s[i] == '%' && i + 2 < s.size()) {
            hi = hexValue(s[i + 1]);
            lo = hexValue(s[i + 2]);
        }
        if (hi >= 0 && lo >= 0) {
            out.push_back(static_cast<char>(hi * 16 + lo));
            i += 2;
        } else {
            out.push_back(s[i] == '+' ? ' ' : s[i]);
        }
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> parseQuery(const std::string& qs) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t start = 0;
    while (start <= qs.size()) {
        auto amp = qs.find('&', start);
        std::string kv = qs.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        if (!kv.empty()) {
            auto eq = kv.find('=');
            out.emplace_back(percentDecode(kv.substr(0, eq)),
                             eq == std::string::npos ? "" : percentDecode(kv.substr(eq + 1)));
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
    return out;
}

std::string queryValue(const std::string& url, const std::string& key) {
    auto q = url.find('?');
    if (q == std::string::npos) return "";
    auto hash = url.find('#', q);
    for (const auto& [k, v] : parseQuery(url.substr(q + 1, hash == std::string::npos ? std::string::npos : hash - q - 1)))
        if (k == key) return v;
    return "";
}

}  // namespace biblo::detail
