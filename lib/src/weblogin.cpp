#include "weblogin.h"

#include <curl/curl.h>

#include <cctype>
#include <map>
#include <vector>

#include "http.h"

namespace biblo::detail {

namespace {

struct Page {
    long status = 0;
    std::string location;  // Location header of a redirect
    std::string body;
    std::string error;     // transport error
};

size_t onBody(char* p, size_t size, size_t n, void* user) {
    static_cast<std::string*>(user)->append(p, size * n);
    return size * n;
}

size_t onHeader(char* p, size_t size, size_t n, void* user) {
    std::string line(p, size * n);
    auto colon = line.find(':');
    if (colon != std::string::npos) {
        std::string name = line.substr(0, colon);
        for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (name == "location") {
            std::string v = line.substr(colon + 1);
            while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front()))) v.erase(0, 1);
            while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
            *static_cast<std::string*>(user) = v;
        }
    }
    return size * n;
}

// One request on a handle that keeps its cookies; redirects are not followed
// here, because the last one goes to biblo://, which curl cannot open.
Page request(CURL* curl, const std::string& url, const std::string* form) {
    Page page;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &page.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, onHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &page.location);
    if (form) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, form->c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(form->size()));
    } else {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    CURLcode rc = curl_easy_perform(curl);
    if (rc != CURLE_OK) {
        page.error = curl_easy_strerror(rc);
        return page;
    }
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &page.status);
    return page;
}

}  // namespace

namespace weblogin {

std::string absolute(const std::string& base, const std::string& loc) {
    if (loc.rfind("http://", 0) == 0 || loc.rfind("https://", 0) == 0 || loc.find("://") != std::string::npos)
        return loc;
    auto scheme = base.find("://");
    auto hostEnd = base.find('/', scheme + 3);
    std::string origin = hostEnd == std::string::npos ? base : base.substr(0, hostEnd);
    if (!loc.empty() && loc[0] == '/') return origin + loc;
    auto slash = base.rfind('/');
    return base.substr(0, slash + 1) + loc;
}

std::string htmlDecode(std::string s) {
    static const std::vector<std::pair<std::string, std::string>> ents{
        {"&amp;", "&"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&lt;", "<"}, {"&gt;", ">"},
        {"&aelig;", "æ"}, {"&oslash;", "ø"}, {"&aring;", "å"}, {"&nbsp;", " "}};
    for (const auto& [from, to] : ents) {
        size_t p = 0;
        while ((p = s.find(from, p)) != std::string::npos) { s.replace(p, from.size(), to); p += to.size(); }
    }
    return s;
}

// Plain find-based scanning rather than std::regex: libstdc++'s regex
// recurses per character and can exhaust the small stacks of e-reader
// threads on a full page.

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isSpace(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

}  // namespace

std::string attr(const std::string& tag, const std::string& name) {
    std::string t = lower(tag), n = lower(name);
    for (size_t at = t.find(n); at != std::string::npos; at = t.find(n, at + 1)) {
        if (at > 0 && !isSpace(t[at - 1])) continue;  // part of another name, e.g. data-name
        size_t p = at + n.size();
        while (p < t.size() && isSpace(t[p])) ++p;
        if (p >= t.size() || t[p] != '=') continue;
        ++p;
        while (p < t.size() && isSpace(t[p])) ++p;
        if (p >= t.size() || t[p] != '"') continue;
        size_t end = t.find('"', p + 1);
        if (end == std::string::npos) return "";
        return htmlDecode(tag.substr(p + 1, end - p - 1));
    }
    return "";
}

bool findForm(const std::string& html, std::string& action, std::vector<std::pair<std::string, std::string>>& hidden) {
    std::string low = lower(html);
    auto at = low.find("borchk-login-form");
    if (at == std::string::npos) return false;
    auto start = low.rfind("<form", at);
    if (start == std::string::npos) return false;
    auto end = low.find("</form>", at);
    std::string form = html.substr(start, end == std::string::npos ? std::string::npos : end - start);
    std::string lowForm = low.substr(start, form.size());
    action = attr(form.substr(0, form.find('>')), "action");
    for (size_t p = lowForm.find("<input"); p != std::string::npos; p = lowForm.find("<input", p + 1)) {
        size_t after = p + 6;
        if (after < lowForm.size() && !isSpace(lowForm[after]) && lowForm[after] != '>' && lowForm[after] != '/')
            continue;  // <inputs ...> is another tag
        size_t close = lowForm.find('>', p);
        std::string tag = form.substr(p, close == std::string::npos ? std::string::npos : close - p + 1);
        std::string name = attr(tag, "name");
        if (lower(attr(tag, "type")) == "hidden" && !name.empty()) hidden.emplace_back(name, attr(tag, "value"));
    }
    return !action.empty();
}

std::string pageError(const std::string& html) {
    std::string low = lower(html);
    for (size_t at = low.find("class=\""); at != std::string::npos; at = low.find("class=\"", at + 1)) {
        size_t valueStart = at + 7;
        size_t valueEnd = low.find('"', valueStart);
        if (valueEnd == std::string::npos) break;
        std::string cls = low.substr(valueStart, valueEnd - valueStart);
        if (cls.find("error") == std::string::npos && cls.find("invalid") == std::string::npos &&
            cls.find("alert") == std::string::npos)
            continue;
        size_t gt = low.find('>', valueEnd);
        if (gt == std::string::npos) break;
        size_t p = gt + 1;
        while (p < html.size() && isSpace(html[p])) ++p;
        size_t lt = html.find('<', p);
        if (lt == std::string::npos || lt - p < 4 || lt - p > 200) continue;
        std::string t = htmlDecode(html.substr(p, lt - p));
        while (!t.empty() && isSpace(t.back())) t.pop_back();
        return t;
    }
    return "";
}

}  // namespace weblogin

using namespace weblogin;

WebLoginResult webLogin(const std::string& authorizeUrl, const std::string& card, const std::string& pin,
                        const std::string& caBundle, const std::string& userAgent) {
    WebLoginResult out;
    CURL* curl = curl_easy_init();
    if (!curl) { out.error = "Could not start a connection"; out.kind = "network"; return out; }
    curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");  // in-memory cookie jar for this sign-in only
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent.empty() ? "Mozilla/5.0" : userAgent.c_str());
    if (!caBundle.empty()) curl_easy_setopt(curl, CURLOPT_CAINFO, caBundle.c_str());

    auto finish = [&](WebLoginResult r) { curl_easy_cleanup(curl); return r; };
    auto fail = [&](const std::string& kind, const std::string& msg) {
        WebLoginResult r;
        r.kind = kind;
        r.error = msg;
        return finish(r);
    };

    // Walk redirects from `url` (GET) until a page, or the biblo:// redirect.
    std::string url = authorizeUrl;
    auto walk = [&](Page page, std::string& finalUrl, std::string& code) -> Page {
        for (int hops = 0; hops < 10; ++hops) {
            if (!page.error.empty() || page.status < 300 || page.status >= 400 || page.location.empty()) return page;
            std::string next = absolute(finalUrl, page.location);
            if (next.rfind("biblo:", 0) == 0) { code = queryValue(next, "code"); return page; }
            finalUrl = next;
            page = request(curl, next, nullptr);
        }
        page.error = "Too many redirects";
        return page;
    };

    std::string code;
    Page page = walk(request(curl, url, nullptr), url, code);
    if (!page.error.empty()) return fail("network", "Could not reach login.bib.dk: " + page.error);
    if (page.status != 200) return fail("unexpected", "login.bib.dk answered HTTP " + std::to_string(page.status));

    std::string action;
    std::vector<std::pair<std::string, std::string>> fields;
    if (!findForm(page.body, action, fields))
        return fail("unexpected", "login.bib.dk did not show the library sign-in form");
    fields.emplace_back("loginBibDkUserId", card);
    fields.emplace_back("pincode", pin);
    std::string body = formEncode(fields);
    std::string postUrl = absolute(url, action);
    url = postUrl;
    page = walk(request(curl, postUrl, &body), url, code);
    // Best effort: clears this copy of the PIN only; libcurl's and the
    // caller's copies, and freed memory, are out of reach.
    for (auto& c : body) c = 0;
    if (!code.empty()) {
        out.ok = true;
        out.code = code;
        return finish(out);
    }
    if (!page.error.empty()) return fail("network", "Could not reach login.bib.dk: " + page.error);
    // Back on the form: the library refused the card or PIN.
    if (page.body.find("borchk-login-form") != std::string::npos) {
        std::string msg = pageError(page.body);
        return fail("credentials", msg.empty() ? "Wrong card number or PIN" : msg);
    }
    return fail("unexpected", "login.bib.dk stopped at a page this app doesn't know (HTTP " +
                                  std::to_string(page.status) + ")");
}

}  // namespace biblo::detail
