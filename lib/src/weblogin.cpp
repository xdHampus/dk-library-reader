#include "weblogin.h"

#include <curl/curl.h>

#include <cctype>
#include <map>
#include <regex>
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

std::string attr(const std::string& tag, const std::string& name) {
    std::regex re("\\b" + name + "\\s*=\\s*\"([^\"]*)\"", std::regex::icase);
    std::smatch m;
    if (std::regex_search(tag, m, re)) return htmlDecode(m[1].str());
    return "";
}

// The library form: its action and the hidden fields it carries.
bool findForm(const std::string& html, std::string& action, std::vector<std::pair<std::string, std::string>>& hidden) {
    auto at = html.find("borchk-login-form");
    if (at == std::string::npos) return false;
    auto start = html.rfind("<form", at);
    auto end = html.find("</form>", at);
    if (start == std::string::npos) return false;
    std::string form = html.substr(start, end == std::string::npos ? std::string::npos : end - start);
    action = attr(form.substr(0, form.find('>')), "action");
    std::regex input("<input\\b[^>]*>", std::regex::icase);
    for (auto it = std::sregex_iterator(form.begin(), form.end(), input); it != std::sregex_iterator(); ++it) {
        std::string tag = it->str();
        std::string type = attr(tag, "type");
        for (auto& c : type) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (type == "hidden" && !attr(tag, "name").empty()) hidden.emplace_back(attr(tag, "name"), attr(tag, "value"));
    }
    return !action.empty();
}

// login.bib.dk explains a failed sign-in in the page; take the first message.
std::string pageError(const std::string& html) {
    std::regex re("class=\"[^\"]*(error|inValid|alert)[^\"]*\"[^>]*>\\s*([^<]{4,200})<", std::regex::icase);
    std::smatch m;
    if (std::regex_search(html, m, re)) {
        std::string t = htmlDecode(m[2].str());
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
        return t;
    }
    return "";
}

std::string queryParam(const std::string& url, const std::string& key) {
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

}  // namespace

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
            if (next.rfind("biblo:", 0) == 0) { code = queryParam(next, "code"); return page; }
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
    // Scrub the form copy holding the PIN.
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
