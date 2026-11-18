#include "http.h"

#include <cpr/cpr.h>

#include <cctype>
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

std::string download(const HttpOptions& opt, const std::string& url, const std::string& path) {
    cpr::Session session;
    session.SetUrl(cpr::Url{url});
    session.SetTimeout(cpr::Timeout{60000});
    if (!opt.caBundle.empty()) session.SetSslOptions(cpr::Ssl(cpr::ssl::CaInfo{std::string(opt.caBundle)}));
    cpr::Response r = session.Get();
    if (r.error) return r.error.message;
    if (r.status_code != 200) return "HTTP " + std::to_string(r.status_code);
    std::string tmp = path + ".part";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return "cannot write " + tmp;
    std::fwrite(r.text.data(), 1, r.text.size(), f);
    std::fclose(f);
    if (std::rename(tmp.c_str(), path.c_str()) != 0) return "cannot write " + path;
    return "";
}

// One decoded value from a URL's query string ("" when absent).
std::string queryValue(const std::string& url, const std::string& key) {
    auto q = url.find('?');
    if (q == std::string::npos) return "";
    std::string rest = url.substr(q + 1);
    size_t start = 0;
    while (start < rest.size()) {
        auto amp = rest.find('&', start);
        std::string kv = rest.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        auto eq = kv.find('=');
        if (kv.substr(0, eq) == key && eq != std::string::npos) {
            std::string v = kv.substr(eq + 1), out;
            for (size_t i = 0; i < v.size(); ++i) {
                if (v[i] == '%' && i + 2 < v.size()) { out.push_back(static_cast<char>(std::stoi(v.substr(i + 1, 2), nullptr, 16))); i += 2; }
                else out.push_back(v[i] == '+' ? ' ' : v[i]);
            }
            return out;
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
    return "";
}


}  // namespace biblo::detail
