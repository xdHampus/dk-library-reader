#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <random>

#include "appid.h"
#include "biblo/biblo.h"
#include "http.h"
#ifdef BIBLO_LOAN_READER
#include "loan_cache.h"
#include "loan_reader.h"
#include <openssl/crypto.h>
#endif
#include "mock.h"
#include "normalize.h"
#include "weblogin.h"

namespace biblo {

const char* version() {
#ifdef BIBLO_VERSION
    return BIBLO_VERSION;
#else
    return "dev";
#endif
}

using namespace detail;

namespace {

int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string randomHex(size_t n) {
    static std::mt19937_64 rng{std::random_device{}() ^ static_cast<uint64_t>(now())};
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) s.push_back(hex[rng() & 15]);
    return s;
}

int intArg(const json& args, const char* key, int dflt) {
    auto it = args.find(key);
    if (it == args.end()) return dflt;
    if (it->is_number()) return it->get<int>();
    if (it->is_string()) {
        try { return std::stoi(it->get<std::string>()); } catch (...) {}
    }
    return dflt;
}

std::string strArg(const json& args, const char* key) {
    auto it = args.find(key);
    if (it == args.end() || !it->is_string()) return "";
    return it->get<std::string>();
}

// "/v1/agencies/746100/series/abc?x=1" -> path "v1/agencies/746100/series/abc", query x=1.
void splitUrl(const std::string& url, std::string& path,
              std::vector<std::pair<std::string, std::string>>& query) {
    std::string u = url;
    auto scheme = u.find("://");
    if (scheme != std::string::npos) {
        auto slash = u.find('/', scheme + 3);
        u = slash == std::string::npos ? "" : u.substr(slash);
    }
    while (!u.empty() && u[0] == '/') u.erase(0, 1);
    auto q = u.find('?');
    path = u.substr(0, q);
    if (q == std::string::npos) return;
    std::string rest = u.substr(q + 1);
    size_t start = 0;
    while (start <= rest.size()) {
        auto amp = rest.find('&', start);
        std::string kv = rest.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        if (!kv.empty()) {
            auto eq = kv.find('=');
            auto decode = [](const std::string& s) {
                std::string out;
                for (size_t i = 0; i < s.size(); ++i) {
                    if (s[i] == '%' && i + 2 < s.size()) {
                        out.push_back(static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16)));
                        i += 2;
                    } else {
                        out.push_back(s[i] == '+' ? ' ' : s[i]);
                    }
                }
                return out;
            };
            query.emplace_back(decode(kv.substr(0, eq)),
                               eq == std::string::npos ? "" : decode(kv.substr(eq + 1)));
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
}

bool isAccountPath(const std::string& path) {
    return path.rfind("v1/user/", 0) == 0 || path.find("/account") != std::string::npos;
}

std::string maskCard(const std::string& card) {
    // Hide the last four digits and show the rest. For a 10-digit CPR number
    // that leaves the birth date, the way Danish services print one:
    // "010190-••••".
    if (card.size() <= 4) return "••••";
    std::string head = card.substr(0, card.size() - 4);
    bool cpr = card.size() == 10 && card.find_first_not_of("0123456789") == std::string::npos;
    return head + (cpr ? "-" : "") + "••••";
}

}  // namespace

struct Client::Impl {
    Config cfg;
    HttpOptions http;
    Mock mock;
    // Everyone signed in on this device: { browseAgency, active, accounts: [ {id, agencyId,
    // card, name, mock, seed, signedIn | accessToken, refreshToken, expiresAt} ] }.
    json store = {{"accounts", json::array()}};
    json session = json::object();  // working copy of the active account; empty when nobody is
    std::string browseAgency;       // the library browsed while signed out
    std::string installationId;
    struct Cached { int64_t at; std::string body; };
    std::map<std::string, Cached> cache;
    std::map<std::string, std::function<Result(const json&)>> ops;
#ifdef BIBLO_LOAN_READER
    std::unique_ptr<LoanReader> reader;
    std::string readerId, readerAccount;
    json readerGrant;
    int64_t readerUntil = 0;
    std::chrono::steady_clock::time_point readerDeadline;

    bool readerActive(const json& args) {
        if (!reader || strArg(args, "reader") != readerId) return false;
        if (readerUntil <= now() || std::chrono::steady_clock::now() >= readerDeadline ||
            findAccount(readerAccount).is_null()) {
            reader.reset();
            return false;
        }
        return true;
    }

    bool offlineReadingEnabled() const {
        const auto* online = std::getenv("BIBLO_WDB_APPROVED");
        const auto* offline = std::getenv("BIBLO_WDB_OFFLINE_APPROVED");
        return online && offline && std::string(online) == "1" && std::string(offline) == "1" &&
            !cfg.loanCacheDir.empty() && !offlineKeyDirectory(str(session, "id")).empty() && signedIn() && !mockAccount();
    }

    std::string offlineKeyDirectory(const std::string& account) const {
        if (const auto* dir = std::getenv("BIBLO_LOAN_KEY_DIR")) return loanAccountDirectory(dir, account);
        return cfg.stateDir.empty() ? "" : loanAccountDirectory(cfg.stateDir + "/loan-keys", account);
    }

    struct OfflineKey {
        std::string bytes;
        ~OfflineKey() { if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size()); }
    };

    Result beginReader(std::unique_ptr<LoanReader> opened, json grant, int64_t started, bool online) {
        const auto remaining = grant.value("until", int64_t{0}) - started;
        if (remaining <= 0) return Result::fail("reader_expired", "This reading session has ended");
        const auto lease = online ? std::min<int64_t>(remaining, 15 * 60) : remaining;
        reader = std::move(opened);
        readerId = randomHex(32);
        readerAccount = str(grant, "account");
        readerGrant = std::move(grant);
        readerUntil = started + lease;
        readerDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(lease);
        return Result::success({{"reader", readerId}, {"sections", reader->sections()}, {"until", readerUntil},
                                {"title", str(readerGrant, "title")}, {"packagePath", reader->packagePath()},
                                {"canSaveOffline", online && offlineReadingEnabled()}});
    }

    Result openLiveLoan(const json& args, OfflineLoan* retained = nullptr, const std::string* offlineKey = nullptr) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
        const auto loanId = strArg(args, "loanId");
        if (loanId.empty()) return Result::fail("not_found", "No loan selected");
        if (mockAccount()) return Result::fail("offline", "Loan downloads require a live library account");
        const auto* approved = std::getenv("BIBLO_WDB_APPROVED");
        if (!approved || std::string(approved) != "1")
            return Result::fail("reader_setup", "Protected reading is awaiting provider approval");
        reader.reset();
        std::string readerKey;
        if (const auto* key = std::getenv("BIBLO_WDB_API_KEY")) readerKey = key;
        if (readerKey.empty() && !cfg.stateDir.empty())
            readerKey = readFile(cfg.stateDir + "/wdb-api-key");
        readerKey.erase(readerKey.find_last_not_of(" \t\r\n") + 1);
        if (readerKey.empty())
            return Result::fail("reader_setup", "The Biblo reader connection isn't configured");
        json response;
        Result current = get(agencyPath("account/loans"), {}, response, true);
        if (!current.ok) return current;
        if (!response.is_object() || !response.contains("data") || !response["data"].is_array())
            return Result::fail("reader_recheck", "Couldn't confirm the loan status");
        const auto& list = response["data"];
        json selected;
        for (const auto& raw : list) {
            const auto id = str(raw, "id");
            if (id.empty()) return Result::fail("reader_recheck", "Couldn't confirm the loan status");
            if (id == loanId) {
                if (!selected.is_null()) return Result::fail("reader_recheck", "Couldn't confirm the loan status");
                selected = loan(raw);
            }
        }
        if (selected.is_object() && selected.value("dueDate", int64_t(0)) <= 0)
            return Result::fail("reader_recheck", "Couldn't confirm the loan status");
        if (!selected.is_object() || selected["dueDate"].get<int64_t>() <= now()) {
            if (retained) clearOfflineCache(loanAccountDirectory(cfg.loanCacheDir, str(session, "id")));
            return Result::fail("not_found", "This loan has ended or is no longer on your account");
        }
        if (str(selected, "format") != "ebook")
            return Result::fail("unsupported", "Only e-book loans can be opened here");
        if (str(selected, "isbn").empty()) {
            json record;
            if (get(agencyPath("records/" + str(selected, "materialId")), {}, record).ok)
                selected["isbn"] = str(record.value("data", json::object()), "isbn");
        }
        HttpRequest req;
        req.method = "POST";
        req.path = "v1/user/wdb-sdk/authorize";
        req.followRedirects = false;
        json auth;
        Result result = api(req, &auth, true);
        if (!result.ok)
            return Result::fail("reader_auth", "Biblo didn't authorize access to its reader", result.status);
        const auto token = str(auth.value("data", json::object()), "wdbToken");
        if (token.empty()) return Result::fail("reader_auth", "Biblo didn't authorize access to its reader");

        std::unique_ptr<LoanReader> opened;
        try {
            pruneLoanCache(cfg.loanCacheDir, now());
            result = downloadLoanEpub(http, token, readerKey, selected, cfg.loanCacheDir, opened, retained);
        } catch (const std::exception&) {
            return Result::fail("reader_download", "The Biblo reader returned an unexpected response");
        }
        if (!result.ok) return result;
        const int64_t until = std::min(selected["dueDate"].get<int64_t>(), result.data.value("checkoutEnd", int64_t(0)));
        const auto started = now();
        json grant{{"until", until}, {"checkedAt", started}, {"account", str(session, "id")},
                   {"loanId", loanId}, {"title", selected.value("title", "")}};
        if (until <= started) return Result::fail("reader_expired", "This reading session has ended");
        if (offlineKey && !opened->saveOffline(loanAccountDirectory(cfg.loanCacheDir, str(session, "id")), *offlineKey, grant))
            return Result::fail("reader_offline_save", "Couldn't update the offline download");
        return beginReader(std::move(opened), std::move(grant), started, true);
    }
#endif

    explicit Impl(Config c)
        : cfg(std::move(c)), mock(cfg.mockDir, cfg.stateDir) {
        http.baseUrl = cfg.baseUrl;
        http.caBundle = cfg.caBundle;
        http.userAgent = cfg.userAgent;
#ifdef BIBLO_LOAN_READER
        pruneLoanCache(cfg.loanCacheDir, now());
#endif
        loadSession();
        installationId = cfg.stateDir.empty() ? "" : readFile(cfg.stateDir + "/installation-id");
        while (!installationId.empty() && std::isspace(static_cast<unsigned char>(installationId.back())))
            installationId.pop_back();
        if (installationId.size() < 10) {
            installationId = randomHex(32);
            if (!cfg.stateDir.empty())
                writeFileAtomic(cfg.stateDir + "/installation-id", installationId + "\n", true);
        }
        registerOps();
    }

    bool mockAll() const { return cfg.mock == "all"; }
    bool mockAccount() const { return cfg.mock == "all" || cfg.mock == "account"; }

    // ------------------------------------------------------------ session

    // Accounts of the other kind (demo vs live) are kept but never shown, so a
    // demo sign-in can't leak into a live run or the other way round.
    std::vector<json> visibleAccounts() const {
        std::vector<json> out;
        for (const auto& a : store.value("accounts", json::array()))
            if (a.value("mock", false) == mockAccount()) out.push_back(a);
        return out;
    }

    json findAccount(const std::string& id) const {
        for (const auto& a : visibleAccounts())
            if (str(a, "id") == id) return a;
        return json();
    }

    void activate(const json& account) {
        session = account.is_object() ? account : json::object();
        mock.use(str(session, "id"), session.contains("seed") ? str(session, "seed") : "");
    }

    void loadSession() {
        if (cfg.stateDir.empty()) return;
        json j = json::parse(readFile(cfg.stateDir + "/accounts.json"), nullptr, false);
        if (j.is_object()) {
            store = j;
        } else {
            // One-account state from before accounts.json.
            json old = json::parse(readFile(cfg.stateDir + "/session.json"), nullptr, false);
            if (old.is_object()) {
                browseAgency = str(old, "agencyId");
                if (old.value("signedIn", false) || !str(old, "accessToken").empty()) {
                    old["id"] = randomHex(8);
                    old["seed"] = "account.json";
                    store["accounts"].push_back(old);
                    store["active"] = old["id"];
                }
            }
        }
        if (!store.contains("accounts") || !store["accounts"].is_array()) store["accounts"] = json::array();
        if (browseAgency.empty()) browseAgency = str(store, "browseAgency");
        json active = findAccount(str(store, "active"));
        if (active.is_null()) {
            auto list = visibleAccounts();
            if (!list.empty()) active = list.front();
        }
        activate(active);
    }

    void saveSession() {
        std::string id = str(session, "id");
        if (!id.empty()) {
            bool found = false;
            for (auto& a : store["accounts"])
                if (str(a, "id") == id) { a = session; found = true; }
            if (!found) store["accounts"].push_back(session);
            store["active"] = id;
        }
        store["browseAgency"] = browseAgency;
        if (cfg.stateDir.empty()) return;
        writeFileAtomic(cfg.stateDir + "/accounts.json", store.dump(1) + "\n", true);
        std::remove((cfg.stateDir + "/session.json").c_str());
    }

    void removeAccount(const std::string& id) {
        json keep = json::array();
        for (const auto& a : store["accounts"])
            if (str(a, "id") != id) keep.push_back(a);
        store["accounts"] = keep;
        if (str(store, "active") == id) store.erase("active");
    }

    bool signedIn() const {
        if (session.empty()) return false;
        if (mockAccount()) return session.value("signedIn", false);
        return !str(session, "accessToken").empty();
    }

    std::string agencyId() const {
        std::string a = str(session, "agencyId");
        if (!a.empty()) return a;
        if (!browseAgency.empty()) return browseAgency;
        return cfg.agencyId;
    }

    // Run fn as another account, then switch back. The active account does
    // not change; tokens the other account refreshes along the way are kept.
    Result asAccount(const std::string& id, const std::function<Result()>& fn) {
        if (id.empty() || id == str(session, "id")) return fn();
        json other = findAccount(id);
        if (other.is_null()) return Result::fail("not_found", "No such account on this device");
        json saved = session;
        activate(other);
        Result r = fn();
        // Keep any token refresh, but leave the device's active account alone.
        std::string keepActive = str(saved, "id");
        saveSession();
        store["active"] = keepActive;
        activate(saved);
        saveSession();
        return r;
    }

    json accountTag() const { return {{"id", str(session, "id")}, {"name", str(session, "name")}}; }

    // Run a list operation for every account (or one), tagging each item.
    Result forAccounts(const json& args, const std::function<Result()>& fn) {
        std::string which = strArg(args, "account");
        if (which.empty()) which = "all";
        if (which != "all") return asAccount(which, [&]() {
            Result r = fn();
            if (r.ok) for (auto& item : r.data) item["account"] = accountTag();
            return r;
        });
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see this");
        json all = json::array();
        for (const auto& acc : visibleAccounts()) {
            Result r = asAccount(str(acc, "id"), [&]() {
                Result one = fn();
                if (one.ok) for (auto& item : one.data) item["account"] = accountTag();
                return one;
            });
            if (!r.ok) return r;
            for (auto& item : r.data) all.push_back(item);
        }
        return Result::success(all);
    }

    // ------------------------------------------------------------ transport

    Result toResult(const HttpResponse& r, json* raw) {
        if (r.status == 0) return Result::fail("network", r.error.empty() ? "Could not reach the library" : r.error);
        json j = json::parse(r.body.empty() ? "{}" : r.body, nullptr, false);
        if (r.status >= 200 && r.status < 300) {
            if (j.is_discarded()) return Result::fail("server", "The library sent an unreadable answer", r.status);
            if (raw) *raw = std::move(j);
            Result ok;
            ok.ok = true;
            ok.status = r.status;
            return ok;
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

    bool refreshIfNeeded() {
        if (mockAccount() || str(session, "refreshToken").empty()) return true;
        int64_t exp = session.value("expiresAt", int64_t(0));
        if (exp > now() + 300) return true;
        return refresh();
    }

    bool refresh() {
        HttpRequest req;
        req.method = "POST";
        req.path = "v1/auth/token-refresh";
        req.contentType = "application/x-www-form-urlencoded";
        req.body = formEncode({{"refresh_token", str(session, "refreshToken")}});
        HttpResponse r = sendAuth(req);
        json tok;
        Result res = toResult(r, &tok);
        if (!res.ok) {
            // The library no longer accepts this person's session: sign just
            // them out; anyone else on the device stays.
            if (r.status == 400 || r.status == 401) {
                removeAccount(str(session, "id"));
                auto rest = visibleAccounts();
                activate(rest.empty() ? json() : rest.front());
                saveSession();
            }
            return false;
        }
        storeTokens(tok);
        return true;
    }

    void storeTokens(const json& tok) {
        session["accessToken"] = str(tok, "access_token");
        std::string rt = str(tok, "refresh_token");
        if (!rt.empty()) session["refreshToken"] = rt;
        session["expiresAt"] = now() + tok.value("expires_in", int64_t(3600));
        session["mock"] = false;
        saveSession();
    }

    void appHeaders(HttpRequest& req) {
        req.headers["x-app"] = kAppHeader;
        req.headers["x-app-type"] = kAppType;
        req.headers["x-installation-id"] = installationId;
        req.headers["x-api-key"] = kApiKey;
    }

    // The v1/auth/* client: HTTP Basic with the app's OAuth client.
    HttpResponse sendAuth(HttpRequest& req) {
        appHeaders(req);
        std::string basic = std::string(kClientId) + ":" + kClientSecret;
        static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string enc;
        int val = 0, bits = -6;
        for (unsigned char c : basic) {
            val = (val << 8) + c;
            bits += 8;
            while (bits >= 0) { enc.push_back(b64[(val >> bits) & 0x3F]); bits -= 6; }
        }
        if (bits > -6) enc.push_back(b64[((val << 8) >> (bits + 8)) & 0x3F]);
        while (enc.size() % 4) enc.push_back('=');
        req.headers["Authorization"] = "Basic " + enc;
        return send(http, req);
    }

    // One API exchange: mock, cache, then network. `raw` gets the parsed body.
    Result api(HttpRequest req, json* raw, bool needsAuth = false) {
        appHeaders(req);
        bool anonymousGet = req.method == "GET" && !needsAuth && !isAccountPath(req.path);
        HttpResponse r;
        if (mockAll() && anonymousGet) {
            if (!mock.serve(req, r))
                return Result::fail("offline", "Not in the offline sample data: " + req.path, 404);
            return toResult(r, raw);
        }
        if (needsAuth) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in to see this");
            if (!refreshIfNeeded()) return Result::fail("unauthorized", "Your session expired. Sign in again.");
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
        r = send(http, req);
        if (needsAuth && r.status == 401 && refresh()) {
            req.headers["Authorization"] = "Bearer " + str(session, "accessToken");
            r = send(http, req);
        }
        if (anonymousGet && r.status == 200) {
            cache[key] = {now(), r.body};
            if (cfg.record) mock.record(req, r);
        }
        return toResult(r, raw);
    }

    Result get(const std::string& path, std::vector<std::pair<std::string, std::string>> query, json& out,
               bool needsAuth = false) {
        HttpRequest req;
        req.path = path;
        req.query = std::move(query);
        return api(req, &out, needsAuth);
    }

    Result getUrl(const std::string& url, json& out) {
        HttpRequest req;
        splitUrl(url, req.path, req.query);
        return api(req, &out);
    }

    std::string agencyPath(const std::string& rest) const { return "v1/agencies/" + agencyId() + "/" + rest; }

    Result needAgency() const {
        return Result::fail("no_library", "Choose your library first");
    }

    // ------------------------------------------------------------ content pages

    // A page's elements are links; each shelf has to be fetched ("hydrated").
    json hydrateShelves(const json& elements, int max) {
        json shelves = json::array();
        for (const auto& el : elements) {
            if ((int)shelves.size() >= max) break;
            std::string type = str(el, "type");
            bool works = type.find("MaterialGrid") != std::string::npos ||
                         type.find("MaterialSlider") != std::string::npos ||
                         type == "AppContentElementRecommendation";
            if (!works || !el.contains("link")) continue;
            json hydrated;
            if (!getUrl(str(el["link"], "url"), hydrated).ok) continue;
            const json d = hydrated.value("data", json::object());
            json items = detail::works(d.value("workResult", json::array()));
            if (items.empty()) continue;
            std::string title = str(d, "title");
            if (title.empty()) title = str(el, "title");
            shelves.push_back({{"id", str(el, "id")}, {"title", title}, {"items", items}});
        }
        return shelves;
    }

    Result page(const std::string& url, int max) {
        json raw;
        Result r = getUrl(url, raw);
        if (!r.ok) return r;
        const json d = raw.value("data", json::object());
        json out{{"title", str(d, "title")}, {"subtitle", str(d, "subtitle")},
                 {"shelves", hydrateShelves(d.value("elements", json::array()), max)}};
        return Result::success(out);
    }

    Result knownPage(const char* which, int max) {
        if (agencyId().empty()) return needAgency();
        json raw;
        Result r = get(agencyPath("content/known-pages"), {}, raw);
        if (!r.ok) return r;
        std::string url = str(raw["data"].value(which, json::object()), "url");
        if (url.empty()) return Result::fail("not_found", "This library has no such page");
        Result p = page(url, max);
        if (p.ok && p.data["title"].get<std::string>().empty())
            p.data["title"] = str(raw["data"][which], "title");
        return p;
    }

    // ------------------------------------------------------------ mock account

    json& acct() { return mock.account(); }

    json quotaTotals() {
        json q = acct().value("quotas", json::object());
        if (!q.contains("totalLoanQuotas")) q["totalLoanQuotas"] = {{"ebook", 4}, {"audiobook", 4}};
        if (!q.contains("totalReservationQuotas")) q["totalReservationQuotas"] = {{"ebook", 3}, {"audiobook", 3}};
        return q;
    }

    json quotaSummary() {
        json q = quotaTotals();
        json used{{"ebook", 0}, {"audiobook", 0}}, usedRes{{"ebook", 0}, {"audiobook", 0}};
        for (const auto& l : acct().value("loans", json::array())) {
            const json& rec = l["record"];
            if (flag(rec, "blueTitle")) continue;  // outside the quota
            std::string f = formatOf(rec.value("materialType", json::object()));
            if (used.contains(f)) used[f] = used[f].get<int>() + 1;
        }
        for (const auto& r : acct().value("reservations", json::array())) {
            std::string f = formatOf(r["details"].value("materialType", json::object()));
            if (usedRes.contains(f)) usedRes[f] = usedRes[f].get<int>() + 1;
        }
        json out = q;
        out["remainingLoanQuotas"] = {
            {"ebook", q["totalLoanQuotas"]["ebook"].get<int>() - used["ebook"].get<int>()},
            {"audiobook", q["totalLoanQuotas"]["audiobook"].get<int>() - used["audiobook"].get<int>()}};
        out["remainingReservationQuotas"] = {
            {"ebook", q["totalReservationQuotas"]["ebook"].get<int>() - usedRes["ebook"].get<int>()},
            {"audiobook", q["totalReservationQuotas"]["audiobook"].get<int>() - usedRes["audiobook"].get<int>()}};
        return out;
    }

    // Raw WorkDto plus the manifestation to act on: the e-book, or with
    // `want` = "audiobook" the audiobook. Without either, the first one.
    Result rawWork(const std::string& id, json& work, json& record, const std::string& want = "") {
        json raw;
        Result r = get(agencyPath("works/" + id), {}, raw);
        if (!r.ok) return r;
        work = raw.value("data", json::object());
        const json vars = work.value("variations", json::array());
        record = json();
        std::string fmt = want.empty() ? "ebook" : want;
        for (const auto& v : vars)
            if (formatOf(v.value("materialType", json::object())) == fmt) { record = v; break; }
        if (record.is_null() && !want.empty())
            return Result::fail("not_found", want == "audiobook" ? "This title has no audiobook" : "This title has no e-book");
        if (record.is_null() && !vars.empty()) record = vars[0];
        if (record.is_null()) return Result::fail("not_found", "This title has no edition to borrow");
        return Result::success(nullptr);
    }

    json recordStub(const json& work, const json& rec) {
        json creators = work.value("creators", json::array());
        json out{{"recordId", str(rec, "recordId")},
                 {"workId", str(work, "id")},
                 {"title", str(work, "title")},
                 {"materialType", rec.value("materialType", json::object())},
                 {"blueTitle", flag(rec, "blueTitle")},
                 {"series", false}};
        std::string cover = str(rec, "coverUrl");
        if (cover.empty()) cover = str(work, "coverUrl");
        if (!cover.empty()) out["coverUrl"] = cover;
        if (!creators.empty() && creators[0].is_string()) out["author"] = creators[0];
        std::string year = str(rec, "year");
        if (!year.empty()) out["publishYear"] = year;
        std::string isbn = str(rec, "isbn");
        if (!isbn.empty()) out["isbn"] = isbn;
        return out;
    }

    // "ebook" (the default) or "audiobook": which edition borrow, reserve and
    // sample act on.
    static std::string formatArg(const json& a) {
        std::string f = a.is_object() && a.contains("format") && a["format"].is_string() ? a["format"].get<std::string>() : "";
        if (f == "audio" || f == "mp3") f = "audiobook";
        if (f == "epub" || f.empty()) f = "ebook";
        return f;
    }

    // The loan of this work in this format, if there is one (a title can be
    // on loan as e-book and as audiobook at the same time).
    static bool hasLoan(const json& loans, const std::string& workId, const json& rec) {
        std::string recordId = rec.value("recordId", "");
        std::string fmt = formatOf(rec.value("materialType", json::object()));
        for (const auto& l : loans) {
            const json& lr = l.value("record", json::object());
            if (!recordId.empty() && lr.value("recordId", "") == recordId) return true;
            if (lr.value("workId", "") != workId) continue;
            if (!lr.contains("materialType") || formatOf(lr["materialType"]) == fmt) return true;
        }
        return false;
    }

    Result mockBorrow(const json& args) {
        std::string id = strArg(args, "id");
        if (id.empty()) return Result::fail("rejected", "No title given");
        json work, rec;
        Result r = rawWork(id, work, rec, formatArg(args));
        if (!r.ok) return r;
        if (hasLoan(acct().value("loans", json::array()), id, rec))
            return Result::fail("already_loaned", "You already have this on loan");
        std::string fmt = formatOf(rec.value("materialType", json::object()));
        bool blue = flag(rec, "blueTitle");
        if (blue) {
            int blueLoans = 0;
            for (const auto& l : acct().value("loans", json::array()))
                if (flag(l["record"], "blueTitle")) ++blueLoans;
            if (blueLoans >= kBlueMax)
                return Result::fail("quota", "You can have at most 30 always-available titles at a time");
        }
        json q = quotaSummary();
        if (!blue && q["remainingLoanQuotas"].value(fmt, 0) <= 0)
            return Result::fail("quota", "You have used all your " + std::string(fmt == "audiobook" ? "audiobook" : "ebook") +
                                         " loans for now");
        int days = acct().value("loanDays", 30);
        json loanDto{{"id", "mock-" + randomHex(12)},
                     {"loanDate", isoTime(now())},
                     {"dueDate", isoTime(now() + int64_t(days) * 86400)},
                     {"isRenewable", false},
                     {"record", recordStub(work, rec)}};
        acct()["loans"].push_back(loanDto);
        // Borrowing a reserved title consumes the reservation.
        json keep = json::array();
        for (const auto& res : acct().value("reservations", json::array()))
            if (str(res["details"], "workId") != id) keep.push_back(res);
        acct()["reservations"] = keep;
        mock.save();
        return Result::success(loan(loanDto));
    }

    Result mockReturn(const json& args) {
        std::string id = strArg(args, "loanId");
        json keep = json::array();
        bool found = false;
        for (const auto& l : acct().value("loans", json::array())) {
            if (str(l, "id") == id) found = true;
            else keep.push_back(l);
        }
        if (!found) return Result::fail("not_found", "No such loan");
        acct()["loans"] = keep;
        mock.save();
        return Result::success(json::object());
    }

    Result mockReserve(const json& args) {
        std::string id = strArg(args, "id");
        for (const auto& r : acct().value("reservations", json::array()))
            if (str(r["details"], "workId") == id) return Result::fail("already_reserved", "You have already reserved this");
        json work, rec;
        Result r = rawWork(id, work, rec, formatArg(args));
        if (!r.ok) return r;
        json stub = recordStub(work, rec);
        stub.erase("series");
        stub.erase("isbn");
        int queue = 1 + static_cast<int>(std::hash<std::string>{}(id) % 9);
        json resv{{"id", "mock-" + randomHex(12)},
                  {"reservationDate", isoTime(now())},
                  {"state", "RESERVED"},
                  {"details", stub},
                  {"digital", {{"loanDate", isoTime(now() + int64_t(queue) * 7 * 86400)}}}};
        acct()["reservations"].push_back(resv);
        mock.save();
        return Result::success(reservation(resv));
    }

    Result mockCancel(const json& args) {
        std::string id = strArg(args, "reservationId");
        json keep = json::array();
        for (const auto& r : acct().value("reservations", json::array()))
            if (str(r, "id") != id) keep.push_back(r);
        acct()["reservations"] = keep;
        mock.save();
        return Result::success(json::object());
    }

    Result mockFavorite(const json& args, bool on) {
        std::string id = strArg(args, "id");
        json favs = acct().value("favorites", json::array());
        json keep = json::array();
        for (const auto& f : favs)
            if (f != id) keep.push_back(f);
        if (on) keep.push_back(id);
        acct()["favorites"] = keep;
        mock.save();
        return Result::success(json::object());
    }

    // ------------------------------------------------------------ operations

    void registerOps() {
        ops["session"] = [this](const json&) {
            json out{{"signedIn", signedIn()}, {"agencyId", agencyId()}, {"mock", cfg.mock},
                     {"canBorrow", true},
                     // Biblo has no early return; only the demo patrons can.
                     {"canReturn", mockAccount()},
                     {"accounts", visibleAccounts().size()}};
            if (signedIn()) {
                out["id"] = str(session, "id");
                out["name"] = str(session, "name");
                out["card"] = str(session, "card");
            }
            return Result::success(out);
        };

        // Everyone signed in on this device; switching needs no PIN.
        ops["accounts"] = [this](const json&) {
            json out = json::array();
            for (const auto& a : visibleAccounts())
                out.push_back({{"id", str(a, "id")}, {"name", str(a, "name")}, {"card", str(a, "card")},
                               {"agencyId", str(a, "agencyId")}, {"active", str(a, "id") == str(session, "id")}});
            return Result::success(out);
        };

        ops["switch_account"] = [this](const json& a) {
            json acc = findAccount(strArg(a, "id"));
            if (acc.is_null()) return Result::fail("not_found", "No such account on this device");
#ifdef BIBLO_LOAN_READER
            reader.reset();
#endif
            activate(acc);
            saveSession();
            return ops["session"](json::object());
        };

        ops["set_agency"] = [this](const json& a) {
            std::string id = strArg(a, "agency");
            if (id.empty()) return Result::fail("rejected", "No library given");
            // Signed in, browsing follows the active card's library; the
            // choice here is for the next sign-in.
            browseAgency = id;
            cfg.agencyId = id;
            saveSession();
            return Result::success({{"agencyId", id}});
        };

        // Card + PIN. Only the mock signs in this way for now: the real flow is
        // a login.bib.dk web form, see login_url / login_code.
        ops["login"] = [this](const json& a) {
            std::string card = strArg(a, "card"), pin = strArg(a, "pin");
            std::string agency = strArg(a, "agency");
            if (agency.empty()) agency = agencyId();
            if (agency.empty()) return needAgency();
            if (card.empty() || pin.empty()) return Result::fail("rejected", "Enter your card number and PIN");
            if (!mockAccount()) {
                // The real thing: login.bib.dk's library form, then the code.
                Result url = ops["login_url"]({{"agency", agency}});
                if (!url.ok) return url;
                WebLoginResult web = webLogin(url.data["url"], card, pin, cfg.caBundle, "");
                if (!web.ok) {
                    std::string code = web.kind == "credentials" ? "wrong_credentials"
                                     : web.kind == "network" ? "network" : "login_failed";
                    return Result::fail(code, web.error);
                }
                return exchangeCode(web.code, agency, maskCard(card));
            }
            // The same card again just switches to it.
            for (const auto& acc : visibleAccounts())
                if (str(acc, "agencyId") == agency && str(acc, "card") == maskCard(card))
                    return ops["switch_account"]({{"id", str(acc, "id")}});
            // Demo patrons: the first starts from account.json, the second
            // from account-2.json, later ones empty.
            size_t n = visibleAccounts().size();
            std::string seed = n == 0 ? "account.json" : n == 1 ? "account-2.json" : "";
            json acc = {{"id", randomHex(8)}, {"signedIn", true}, {"mock", true}, {"agencyId", agency},
                        {"card", maskCard(card)}, {"seed", seed}};
            activate(acc);
            session["name"] = acct().value("name", "Reader " + std::to_string(n + 1));
            saveSession();
            return ops["session"](json::object());
        };

        ops["login_url"] = [this](const json& a) {
            std::string agency = strArg(a, "agency");
            if (agency.empty()) agency = agencyId();
            if (agency.empty()) return needAgency();
            std::string url = std::string(kLoginBase) + "/oauth/authorize?" +
                              formEncode({{"response_type", "code"}, {"client_id", kClientId},
                                          {"redirect_uri", kRedirectUri}, {"force_login", "1"},
                                          {"agency", agency}});
            return Result::success({{"url", url}, {"redirectUri", kRedirectUri}});
        };

        ops["login_code"] = [this](const json& a) {
            std::string code = strArg(a, "code");
            if (code.empty()) return Result::fail("rejected", "No authorization code");
            std::string agency = strArg(a, "agency");
            if (agency.empty()) agency = agencyId();
            return exchangeCode(code, agency, "");
        };

        // Signs out one account (default: the active one); the next one left
        // becomes active.
        ops["logout"] = [this](const json& a) {
            std::string id = strArg(a, "account");
            if (id.empty()) id = str(session, "id");
            if (id.empty()) return Result::success(json::object());
#ifdef BIBLO_LOAN_READER
            if (id == readerAccount) reader.reset();
            clearLoanCache(cfg.loanCacheDir);
            clearOfflineCache(loanAccountDirectory(cfg.loanCacheDir, id));
            clearOfflineKey(offlineKeyDirectory(id));
#endif
            asAccount(id, [&]() {
                if (!mockAccount() && !str(session, "accessToken").empty()) {
                    HttpRequest req;
                    req.method = "POST";
                    req.path = "v1/auth/logout";
                    req.contentType = "application/json";
                    req.body = json{{"accessToken", str(session, "accessToken")}}.dump();
                    sendAuth(req);  // best effort: the local session goes regardless
                }
                if (mockAccount()) mock.reset();
                return Result::success(nullptr);
            });
            if (browseAgency.empty()) browseAgency = agencyId();
            bool wasActive = id == str(session, "id");
            removeAccount(id);
            if (wasActive) {
                auto rest = visibleAccounts();
                activate(rest.empty() ? json() : rest.front());
            }
            saveSession();
            return ops["session"](json::object());
        };

        // ---- catalogue (anonymous)

        ops["agencies"] = [this](const json&) {
            json raw;
            Result r = get("v1/agencies", {}, raw);
            if (!r.ok) return r;
            json out = json::array();
            for (const auto& a : raw.value("data", json::array())) out.push_back(agency(a));
            std::sort(out.begin(), out.end(), [](const json& x, const json& y) {
                return x["name"].get<std::string>() < y["name"].get<std::string>();
            });
            return Result::success(out);
        };

        ops["agency"] = [this](const json& a) {
            std::string id = strArg(a, "agency");
            if (id.empty()) id = agencyId();
            if (id.empty()) return needAgency();
            json raw;
            Result r = get("v1/agencies/" + id, {}, raw);
            if (!r.ok) return r;
            json out = agency(raw.value("data", json::object()));
            json cfgRaw;
            if (get("v1/agencies/" + id + "/configuration", {}, cfgRaw).ok) {
                const json& d = cfgRaw["data"];
                if (d.contains("loans") && d["loans"].is_object())
                    out["loanDays"] = d["loans"]["digitalLoanDuration"];
                if (d.contains("preferences")) out["logo"] = str(d["preferences"], "municipalityLogoUrl");
            }
            return Result::success(out);
        };

        ops["front_page"] = [this](const json& a) { return knownPage("explore", intArg(a, "max", 8)); };
        ops["always_loanable"] = [this](const json& a) { return knownPage("alwaysLoanable", intArg(a, "max", 8)); };
        ops["page"] = [this](const json& a) { return page(strArg(a, "url"), intArg(a, "max", 8)); };

        ops["categories"] = [this](const json&) {
            if (agencyId().empty()) return needAgency();
            json raw;
            Result r = get(agencyPath("content/categories"), {}, raw);
            if (!r.ok) return r;
            json out = json::array();
            for (const auto& c : raw.value("data", json::array())) {
                json cat{{"id", str(c, "id")}, {"title", str(c, "title")}};
                std::string icon = str(c, "icon");
                if (!icon.empty()) cat["icon"] = icon;
                out.push_back(cat);
            }
            return Result::success(out);
        };

        ops["category"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            std::string id = strArg(a, "id");
            json raw;
            // The list carries every category's elements already; one request.
            Result r = get(agencyPath("content/categories"), {}, raw);
            if (!r.ok) return r;
            for (const auto& c : raw.value("data", json::array())) {
                if (str(c, "id") != id) continue;
                json out{{"title", str(c, "title")},
                         {"shelves", hydrateShelves(c.value("elements", json::array()), intArg(a, "max", 8))}};
                return Result::success(out);
            }
            return Result::fail("not_found", "No such category");
        };

        ops["search"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            std::string q = strArg(a, "query");
            if (q.empty()) return Result::fail("rejected", "Nothing to search for");
            int offset = intArg(a, "offset", 0), limit = intArg(a, "limit", 20);
            std::vector<std::pair<std::string, std::string>> query{
                {"q", q}, {"offset", std::to_string(offset)}, {"limit", std::to_string(limit)}};
            std::string type = strArg(a, "type");
            query.emplace_back("type", type.empty() ? "all" : type);
            // Optional facet filters: { filters = { materialTypesGeneral = {"e-bøger"} } }
            if (a.contains("filters") && a["filters"].is_object())
                for (const auto& [k, v] : a["filters"].items())
                    for (const auto& item : v.is_array() ? v : json::array({v}))
                        if (item.is_string()) query.emplace_back(k, item.get<std::string>());
            json raw;
            Result r = get(agencyPath("search/works"), query, raw);
            if (!r.ok) return r;
            if (offset == 0) rememberSearch(q);
            const json d = raw.value("data", json::object());
            return Result::success({{"total", d.value("hitcount", 0)}, {"offset", offset},
                                    {"items", detail::works(d.value("works", json::array()))}});
        };

        ops["suggest"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            json raw;
            Result r = get(agencyPath("search/suggest"), {{"q", strArg(a, "query")}}, raw);
            if (!r.ok) return r;
            json out = json::array();
            // "George Orwell (forfatter)" -> label "George Orwell", kind "author",
            // and the search the app would run: query + type from the url.
            for (const auto& l : raw.value("data", json::array())) {
                std::string title = str(l, "title"), url = str(l, "url"), label = title;
                auto paren = label.rfind(" (");
                if (paren != std::string::npos && !label.empty() && label.back() == ')') label.erase(paren);
                std::string query = detail::queryValue(url, "q"), type = detail::queryValue(url, "type");
                std::string kind = type == "creator" ? "author" : type;
                out.push_back({{"title", title}, {"label", label}, {"kind", kind},
                               {"query", query.empty() ? label : query}, {"type", type}, {"url", url}});
            }
            return Result::success(out);
        };

        ops["work"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            std::string id = strArg(a, "id");
            if (id.empty()) return Result::fail("rejected", "No title given");
            json raw, status;
            Result r = get(agencyPath("works/" + id), {}, raw);
            if (!r.ok) return r;
            get(agencyPath("works/" + id + "/material-type-status"), {}, status);  // optional
            json w = workFull(raw.value("data", json::object()), status.value("data", json::array()));
            // The title exists, but not for this municipality's patrons.
            if (raw.value("isExternal", false)) w["external"] = true;
            // The patron's own relationship to the title.
            // Loans and reservations from anyone on the device (each tagged
            // with whose it is); want-to-read is the active account's.
            if (signedIn() && !mockAccount()) {
                json favs;
                if (get("v1/user/favorites", {}, favs, true).ok)
                    for (const auto& f : favs.value("data", json::array()))
                        if (str(f, "id") == id) w["favorite"] = true;
                for (const auto& accEntry : visibleAccounts()) {
                    asAccount(str(accEntry, "id"), [&]() {
                        json list;
                        if (patronGet("account/loans", list).ok)
                            for (const auto& l : list)
                                if (str(l["record"], "workId") == id && !w.contains("loan")) {
                                    w["loan"] = loan(l);
                                    w["loan"]["account"] = accountTag();
                                }
                        if (patronGet("account/reservations", list).ok)
                            for (const auto& res : list)
                                if (str(res["details"], "workId") == id && !w.contains("reservation")) {
                                    w["reservation"] = reservation(res);
                                    w["reservation"]["account"] = accountTag();
                                }
                        return Result::success(nullptr);
                    });
                }
            }
            if (signedIn() && mockAccount()) {
                for (const auto& f : acct().value("favorites", json::array()))
                    if (f == id) w["favorite"] = true;
                for (const auto& accEntry : visibleAccounts()) {
                    asAccount(str(accEntry, "id"), [&]() {
                        for (const auto& l : acct().value("loans", json::array()))
                            if (str(l["record"], "workId") == id && !w.contains("loan")) {
                                w["loan"] = loan(l);
                                w["loan"]["account"] = accountTag();
                            }
                        for (const auto& res : acct().value("reservations", json::array()))
                            if (str(res["details"], "workId") == id && !w.contains("reservation")) {
                                w["reservation"] = reservation(res);
                                w["reservation"]["account"] = accountTag();
                            }
                        return Result::success(nullptr);
                    });
                }
            }
            return Result::success(w);
        };

        // Any related-works link from a Work (author, series, recommendations)
        // or a search suggestion.
        ops["related"] = [this](const json& a) {
            json raw;
            Result r = getUrl(strArg(a, "url"), raw);
            if (!r.ok) return r;
            const json d = raw.value("data", json());
            json items = d.is_object() ? detail::works(d.value("works", json::array())) : detail::works(d);
            return Result::success(items);
        };

        // ---- patron

        ops["account"] = [this](const json&) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in to see your account");
            json acc, quotas, loans, resv;
            Result r = accountRaw(acc, quotas, loans, resv);
            if (!r.ok) return r;
            std::string name = str(acc, "name");
            if (name.empty()) name = str(session, "name");
            json out{{"id", str(session, "id")}, {"name", name}, {"card", str(session, "card")}, {"agencyId", agencyId()},
                     {"loans", loans.size()}, {"reservations", resv.size()}};
            if (mockAccount()) {
                out["favorites"] = acct().value("favorites", json::array()).size();
            } else {
                json favs;
                if (get("v1/user/favorites", {}, favs, true).ok) out["favorites"] = favs.value("data", json::array()).size();
            }
            json ag;
            if (get("v1/agencies/" + agencyId(), {}, ag).ok) out["agencyName"] = str(ag["data"], "name");
            json qs = json::array();
            for (const char* kind : {"ebook", "audiobook"}) {
                int total = quotas["totalLoanQuotas"].value(kind, 0);
                int left = quotas["remainingLoanQuotas"].value(kind, 0);
                qs.push_back({{"kind", kind}, {"used", total - left}, {"max", total}});
            }
            out["quotas"] = qs;
            out["reservationMax"] = quotas["totalReservationQuotas"].value("ebook", 0);
            out["loanDays"] = mockAccount() ? acct().value("loanDays", 30) : 30;
            // Always-available titles have their own cap.
            int blueUsed = 0;
            for (const auto& l : loans)
                if (l.contains("record") && flag(l["record"], "blueTitle")) ++blueUsed;
            out["blueUsed"] = blueUsed;
            out["blueMax"] = kBlueMax;
            // Contact details and whether reminders go to them.
            const json email = acc.value("email", json());
            if (email.is_object())
                out["email"] = {{"address", str(email, "emailAddress")}, {"notify", flag(email, "receiveNotification")}};
            const json phone = acc.value("phoneNumber", json());
            if (phone.is_object())
                out["phone"] = {{"number", str(phone, "phoneNumber")}, {"notify", flag(phone, "receiveNotification")}};
            // Unpaid fees and unread messages, for banners and badges.
            Result fees = ops["fees"](json::object());
            double owed = 0;
            if (fees.ok) for (const auto& f : fees.data) owed += f.value("amount", 0.0);
            out["feesOutstanding"] = owed;
            Result msgs = ops["messages"](json::object());
            int unread = 0;
            if (msgs.ok) for (const auto& m : msgs.data) if (!m.value("seen", false)) ++unread;
            out["unreadMessages"] = unread;
            json cfgRaw;
            if (get(agencyPath("configuration"), {}, cfgRaw).ok)
                out["pinLength"] = cfgRaw["data"]["pincodeRules"].value("pinLength", 4);
            return Result::success(out);
        };

        ops["loans"] = [this](const json&) {
            json raw;
            Result r = patronGet("account/loans", raw);
            if (!r.ok) return r;
            json out = json::array();
            for (const auto& l : raw) out.push_back(loan(l));
            std::sort(out.begin(), out.end(), [](const json& x, const json& y) {
                return x["dueDate"].get<int64_t>() < y["dueDate"].get<int64_t>();
            });
            return Result::success(out);
        };

        ops["reservations"] = [this](const json&) {
            json raw;
            Result r = patronGet("account/reservations", raw);
            if (!r.ok) return r;
            json out = json::array();
            for (const auto& x : raw) out.push_back(reservation(x));
            return Result::success(out);
        };

        ops["favorites"] = [this](const json&) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in to see your list");
            json out = json::array();
            if (mockAccount()) {
                for (const auto& id : acct().value("favorites", json::array())) {
                    json raw;
                    if (get(agencyPath("works/" + id.get<std::string>()), {}, raw).ok)
                        out.push_back(workFull(raw["data"], json::array()));
                }
                return Result::success(out);
            }
            json raw;
            Result r = get("v1/user/favorites", {}, raw, true);
            if (!r.ok) return r;
            for (const auto& w : raw.value("data", json::array())) out.push_back(workFull(w, json::array()));
            return Result::success(out);
        };

        // Borrowing is mocked: a real checkout returns the book's key wrapped
        // to a key pair the client generates, which this library does not do.
        ops["borrow"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in to borrow");
            if (mockAccount()) return mockBorrow(a);
            // Creating the loan needs no keys: the key exchange only happens
            // when a reader opens the book. So this is the real thing.
            // Borrowing what you already have answers 200 with the existing
            // loan; say so instead of pretending it was borrowed again.
            json work, rec;
            Result r = rawWork(strArg(a, "id"), work, rec, formatArg(a));
            if (!r.ok) return r;
            json current;
            if (patronGet("account/loans", current).ok && hasLoan(current, strArg(a, "id"), rec))
                return Result::fail("already_loaned", "You already have this on loan");
            HttpRequest req;
            req.method = "POST";
            req.path = agencyPath("account/loans");
            req.contentType = "application/json";
            req.body = json{{"recordId", str(rec, "recordId")}}.dump();
            json raw;
            r = api(req, &raw, true);
            if (!r.ok) {
                if (r.status == 409) return Result::fail("already_loaned", "You already have this on loan", r.status);
                if (r.status == 422 || r.status == 403) r.code = "quota";
                return r;
            }
            return Result::success(loan(raw.value("data", json::object())));
        };

        ops["return"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            if (!mockAccount())
                // Biblo has no early return for e-books and audiobooks: the
                // return endpoint is for Mit Biblo (403 for app type biblo).
                return Result::fail("unsupported", "Biblo loans can't be returned early. They end by themselves when the loan period is over.");
            return mockReturn(a);
        };

        ops["reserve"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in to reserve");
            if (mockAccount()) return mockReserve(a);
            json work, rec;
            Result r = rawWork(strArg(a, "id"), work, rec, formatArg(a));
            if (!r.ok) return r;
            // Reserving an e-book that is available borrows it on the spot
            // (seen 2026-11-18), so only reserve what is actually out.
            json status;
            if (get(agencyPath("works/" + strArg(a, "id") + "/material-type-status"), {}, status).ok)
                for (const auto& s2 : status.value("data", json::array()))
                    if (formatOf(s2.value("materialType", json::object())) == formatOf(rec.value("materialType", json::object())) &&
                        flag(s2, "available"))
                        return Result::fail("available", "It's available now, so there's nothing to reserve");
            HttpRequest req;
            req.method = "POST";
            req.path = agencyPath("account/reservations");
            req.contentType = "application/json";
            req.body = json{{"recordIds", {str(rec, "recordId")}}}.dump();
            json raw;
            r = api(req, &raw, true);
            if (!r.ok) return r;
            const json d = raw.value("data", json::array());
            return Result::success(d.empty() ? json::object() : reservation(d[0]));
        };

        ops["cancel_reservation"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            if (mockAccount()) return mockCancel(a);
            HttpRequest req;
            req.method = "DELETE";
            req.path = agencyPath("account/reservations");
            req.query = {{"reservationIds", strArg(a, "reservationId")}};
            return api(req, nullptr, true);
        };

        ops["favorite"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            bool on = a.value("on", true);
            if (mockAccount()) return mockFavorite(a, on);
            HttpRequest req;
            if (on) {
                req.method = "PUT";
                req.path = "v1/user/favorites";
                req.contentType = "application/json";
                req.body = json{{"workId", strArg(a, "id")}}.dump();
            } else {
                req.method = "DELETE";
                req.path = "v1/user/favorites/" + strArg(a, "id");
            }
            return api(req, nullptr, true);
        };

        // ---- what Biblo's own app also has

        // A title's free sample, saved locally: the e-book's (an ordinary
        // EPUB) or, with format "audiobook", the audiobook's (MP3).
        ops["sample"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            std::string fmt = formatArg(a);
            json work, rec;
            Result r = rawWork(strArg(a, "id"), work, rec, fmt);
            if (!r.ok) return r;
            bool audio = fmt == "audiobook";
            std::string ext = audio ? "mp3" : "epub";
            std::string recordId = str(rec, "recordId");
            json raw;
            r = get(agencyPath("records/" + recordId + "/sample"), {{"format", ext}}, raw);
            if (!r.ok) return r;
            std::string url = str(raw.value("data", json::object()), "sampleUrl");
            if (url.empty()) return Result::fail("not_found", "This title has no sample");
            std::string dir = (cfg.stateDir.empty() ? std::string("/tmp") : cfg.stateDir) + "/samples";
            writeFileAtomic(dir + "/.keep", "");
            std::string name = str(rec, "isbn");
            if (name.empty()) { name = recordId; for (auto& c : name) if (c == ':') c = '_'; }
            std::string path = dir + "/" + name + "." + ext;
            if (readFile(path).empty()) {
                std::string err = download(http, url, path);
                if (!err.empty()) return Result::fail("network", "Could not download the sample: " + err);
            }
            return Result::success({{"path", path}, {"url", url}, {"format", fmt}, {"title", str(work, "title")},
                                    {"creator", work.value("creators", json::array()).empty() ? "" :
                                                work["creators"][0].get<std::string>()}});
        };

        ops["read_loan"] = [this](const json& args) {
#ifdef BIBLO_LOAN_READER
            return openLiveLoan(args);
#else
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            if (mockAccount()) return Result::fail("offline", "Loan downloads require a live library account");
            (void)args;
            return Result::fail("reader_setup", "This build doesn't include the Biblo loan reader");
#endif
        };

        ops["offline_loan_available"] = [this](const json&) {
#ifdef BIBLO_LOAN_READER
            const auto account = str(session, "id");
            return Result::success({{"available", offlineReadingEnabled() &&
                hasOfflineCache(loanAccountDirectory(cfg.loanCacheDir, account))}});
#else
            return Result::success({{"available", false}});
#endif
        };

        ops["save_offline_loan"] = [this](const json& args) {
#ifdef BIBLO_LOAN_READER
            if (!offlineReadingEnabled() || !readerActive(args))
                return Result::fail("reader_expired", "This reading session has ended");
            OfflineKey key{offlineAccountKey(offlineKeyDirectory(readerAccount), true)};
            if (key.bytes.empty()) return Result::fail("reader_offline_save", "Couldn't store the offline key");
            if (reader->saveOffline(loanAccountDirectory(cfg.loanCacheDir, readerAccount), key.bytes, readerGrant))
                return Result::success(nullptr);
            return Result::fail("reader_offline_save", "Couldn't save the offline download");
#else
            (void)args;
            return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
        };

        ops["open_offline_loan"] = [this](const json& args) {
#ifdef BIBLO_LOAN_READER
            if (!offlineReadingEnabled()) return Result::fail("reader_setup", "Offline reading is unavailable");
            const auto account = str(session, "id");
            const auto dir = loanAccountDirectory(cfg.loanCacheDir, account);
            OfflineKey key{offlineAccountKey(offlineKeyDirectory(account), false)};
            auto saved = key.bytes.empty() ? nullptr : loadOfflineLoan(dir, key.bytes);
            if (!saved) return Result::fail("reader_offline_key", "Couldn't unlock the offline download. Save it again while online.");
            const auto owner = str(saved->metadata, "account");
            const auto id = str(saved->metadata, "loanId");
            if (owner != account || id.empty())
                return Result::fail("unauthorized", "Sign in with the account that saved this download");
            if (flag(args, "recheck"))
                return openLiveLoan({{"loanId", id}}, saved.get(), &key.bytes);
            const auto started = now();
            if (!offlineLoanUsable(saved->metadata, started))
                return Result::fail("reader_recheck", "Connect to check whether this loan was renewed");
            auto opened = LoanReader::resumeOffline(*saved);
            if (!opened) return Result::fail("reader_format", "Couldn't open the downloaded e-book");
            saved->metadata["lastOpenedAt"] = started;
            if (!opened->saveOffline(dir, key.bytes, saved->metadata))
                return Result::fail("reader_offline_save", "Couldn't update the offline download");
            return beginReader(std::move(opened), std::move(saved->metadata), started, false);
#else
            (void)args;
            return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
        };

        ops["loan_reader_status"] = [this](const json& args) {
#ifdef BIBLO_LOAN_READER
            if (readerActive(args)) return Result::success(nullptr);
#else
            (void)args;
#endif
            return Result::fail("reader_expired", "This reading session has ended");
        };
        ops["loan_reader_section"] = [this](const json& args) {
#ifdef BIBLO_LOAN_READER
            if (readerActive(args)) {
                const auto section = args.find("section");
                if (section != args.end() && section->is_number_integer()) {
                    auto result = reader->section(section->get<size_t>());
                    if (readerActive(args)) return result;
                }
            }
#else
            (void)args;
#endif
            return Result::fail("reader_expired", "This reading session has ended");
        };
        ops["close_loan_reader"] = [this](const json& args) {
#ifdef BIBLO_LOAN_READER
            if (strArg(args, "reader") == readerId) reader.reset();
#else
            (void)args;
#endif
            return Result::success(nullptr);
        };

        // Search filters (Biblo's "Tilpas"): [{id, name, values: [{key, term}]}].
        // The keys go back into search as { filters = { <id> = {<key>, ...} } }.
        ops["facets"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            json raw;
            Result r = get(agencyPath("search/facets"), {{"q", strArg(a, "query")}, {"valuesLimit", "8"}}, raw);
            if (!r.ok) return r;
            json out = json::array();
            for (const auto& f : raw["data"].value("facets", json::array())) {
                json values = json::array();
                for (const auto& v : f.value("values", json::array()))
                    values.push_back({{"key", str(v, "key")}, {"term", str(v, "term")}});
                out.push_back({{"id", str(f, "id")}, {"name", str(f, "name")}, {"values", values}});
            }
            return Result::success(out);
        };

        ops["recent_searches"] = [this](const json&) { return Result::success(recentSearches()); };

        // The library's messages to the patron, newest first.
        ops["messages"] = [this](const json&) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in to see messages from the library");
            json list;
            if (mockAccount()) {
                list = acct().value("messages", json::array());
            } else {
                json raw;
                Result r = get("v1/user/messages", {}, raw, true);
                if (!r.ok) return r;
                list = raw["data"].value("messages", json::array());
            }
            json out = json::array();
            for (const auto& m : list)
                out.push_back({{"id", str(m, "id")}, {"title", str(m, "title")}, {"body", str(m, "body")},
                               {"created", parseTime(str(m, "created"))}, {"seen", flag(m, "seen")},
                               {"contentPath", str(m, "contentPath")}});
            std::sort(out.begin(), out.end(), [](const json& x, const json& y) {
                return x["created"].get<int64_t>() > y["created"].get<int64_t>();
            });
            return Result::success(out);
        };

        ops["message_seen"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            std::string id = strArg(a, "id");
            if (mockAccount()) {
                for (auto& m : acct()["messages"]) if (str(m, "id") == id) m["seen"] = true;
                mock.save();
                return Result::success(json::object());
            }
            HttpRequest req;
            req.method = "PUT";
            req.path = "v1/user/messages/" + id + "/mark-as-seen";
            return api(req, nullptr, true);
        };

        ops["delete_messages"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            std::vector<std::string> ids;
            for (const auto& i : a.value("ids", json::array())) if (i.is_string()) ids.push_back(i);
            if (mockAccount()) {
                json keep = json::array();
                for (const auto& m : acct().value("messages", json::array()))
                    if (std::find(ids.begin(), ids.end(), str(m, "id")) == ids.end()) keep.push_back(m);
                acct()["messages"] = keep;
                mock.save();
                return Result::success(json::object());
            }
            HttpRequest req;
            req.method = "DELETE";
            req.path = "v1/user/messages";
            for (const auto& id : ids) req.query.emplace_back("messageIds", id);
            return api(req, nullptr, true);
        };

        // Unpaid fees: [{id, amount (DKK), reason, created, due}].
        ops["fees"] = [this](const json&) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            json list;
            if (mockAccount()) {
                list = acct().value("fees", json::array());
            } else {
                json raw;
                Result r = get(agencyPath("account/fees"), {}, raw, true);
                if (!r.ok) return r;
                list = raw.value("data", json::array());
            }
            json out = json::array();
            for (const auto& f : list) {
                json fee{{"id", str(f, "feeId")}, {"amount", f.value("amountInDKK", 0.0)}, {"reason", str(f, "reason")},
                         {"created", parseTime(str(f, "createdAt"))}};
                if (!str(f, "dueDate").empty()) fee["due"] = parseTime(str(f, "dueDate"));
                out.push_back(fee);
            }
            return Result::success(out);
        };

        // Renew one or more loans: { loanIds = {...} } -> [Loan] with renewed dates.
        ops["renew"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            std::vector<std::string> ids;
            for (const auto& i : a.value("loanIds", json::array())) if (i.is_string()) ids.push_back(i);
            if (!strArg(a, "loanId").empty()) ids.push_back(strArg(a, "loanId"));
            if (ids.empty()) return Result::fail("rejected", "No loan given");
            json out = json::array();
            if (mockAccount()) {
                for (auto& l : acct()["loans"]) {
                    if (std::find(ids.begin(), ids.end(), str(l, "id")) == ids.end()) continue;
                    if (!flag(l, "isRenewable")) return Result::fail("not_renewable", "This loan can't be renewed");
                    l["dueDate"] = isoTime(parseTime(str(l, "dueDate")) + 30 * 86400);
                    l["isRenewable"] = false;  // once
                    out.push_back(loan(l));
                }
                mock.save();
                return Result::success(out);
            }
            HttpRequest req;
            req.method = "POST";
            req.path = agencyPath("account/loans/renew");
            for (const auto& id : ids) req.query.emplace_back("loanIds", id);
            json raw;
            Result r = api(req, &raw, true);
            if (!r.ok) return r;
            for (const auto& x : raw.value("data", json::array())) out.push_back(loan(x.value("loanDetails", json::object())));
            return Result::success(out);
        };

        // A reservation that is ready becomes a loan. Like borrow, real
        // checkout is not implemented, so only the demo patrons can.
        ops["convert_reservation"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            std::string rid = strArg(a, "reservationId");
            if (!mockAccount()) {
                // A ready digital reservation becomes a loan through its claim.
                std::string claim = strArg(a, "claimId");
                if (claim.empty()) {
                    json list;
                    if (patronGet("account/reservations", list).ok)
                        for (const auto& r : list)
                            if (str(r, "id") == rid && r.contains("claim") && r["claim"].is_object()) claim = str(r["claim"], "id");
                }
                if (claim.empty()) return Result::fail("rejected", "It isn't your turn yet");
                HttpRequest req;
                req.method = "POST";
                req.path = agencyPath("account/reservations/convert");
                req.contentType = "application/json";
                req.body = json{{"claimIds", {claim}}}.dump();
                json raw;
                Result r = api(req, &raw, true);
                if (!r.ok) return r;
                for (const auto& x : raw.value("data", json::array()))
                    if (!x.value("success", false)) return Result::fail("rejected", "The library couldn't lend it right now");
                return Result::success({{"reservationId", rid}});
            }
            for (const auto& r : acct().value("reservations", json::array()))
                if (str(r, "id") == rid) {
                    if (str(r, "state") != "READY_FOR_PICKUP") return Result::fail("rejected", "It isn't your turn yet");
                    return mockBorrow({{"id", str(r["details"], "workId")}, {"fromReservation", true}});
                }
            return Result::fail("not_found", "No such reservation");
        };

        // Contact details and reminders: { email = "...", emailNotify = true,
        // phone = "...", phoneNotify = false }. An empty string removes one.
        ops["update_contact"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            if (mockAccount()) {
                if (a.contains("email")) {
                    if (strArg(a, "email").empty()) acct().erase("email");
                    else acct()["email"] = {{"emailAddress", strArg(a, "email")}, {"receiveNotification", a.value("emailNotify", true)}};
                } else if (a.contains("emailNotify") && acct().contains("email")) {
                    acct()["email"]["receiveNotification"] = a.value("emailNotify", true);
                }
                if (a.contains("phone")) {
                    if (strArg(a, "phone").empty()) acct().erase("phoneNumber");
                    else acct()["phoneNumber"] = {{"phoneNumber", strArg(a, "phone")}, {"receiveNotification", a.value("phoneNotify", true)}};
                } else if (a.contains("phoneNotify") && acct().contains("phoneNumber")) {
                    acct()["phoneNumber"]["receiveNotification"] = a.value("phoneNotify", true);
                }
                mock.save();
                return ops["account"](json::object());
            }
            // The server wants the address (or number) with every change,
            // even a reminder toggle, so fill in the current one.
            json current;
            if (get(agencyPath("account"), {}, current, true).ok) current = current.value("data", json::object());
            const json curEmail = current.value("email", json());
            const json curPhone = current.value("phoneNumber", json());
            json body = json::object();
            if (a.contains("email") || a.contains("emailNotify")) {
                if (a.contains("email") && strArg(a, "email").empty()) body["email"] = nullptr;
                else {
                    json e = json::object();
                    e["address"] = a.contains("email") ? strArg(a, "email") : str(curEmail, "emailAddress");
                    if (str(e, "address").empty()) return Result::fail("rejected", "There is no email address to change");
                    if (!a.contains("emailNotify") && curEmail.is_object())
                        e["receiveNotification"] = flag(curEmail, "receiveNotification");
                    if (a.contains("emailNotify")) e["receiveNotification"] = a.value("emailNotify", true);
                    body["email"] = e;
                }
            }
            if (a.contains("phone") || a.contains("phoneNotify")) {
                if (a.contains("phone") && strArg(a, "phone").empty()) body["phone"] = nullptr;
                else {
                    json p = json::object();
                    p["number"] = a.contains("phone") ? strArg(a, "phone") : str(curPhone, "phoneNumber");
                    if (str(p, "number").empty()) return Result::fail("rejected", "There is no phone number to change");
                    if (!a.contains("phoneNotify") && curPhone.is_object())
                        p["receiveNotification"] = flag(curPhone, "receiveNotification");
                    if (a.contains("phoneNotify")) p["receiveNotification"] = a.value("phoneNotify", true);
                    body["phone"] = p;
                }
            }
            HttpRequest req;
            req.method = "PATCH";
            req.path = agencyPath("account");
            req.contentType = "application/json";
            req.body = body.dump();
            Result r = api(req, nullptr, true);
            if (!r.ok) return r;
            return ops["account"](json::object());
        };

        // Change the library PIN: { old = "1234", new = "5678" }.
        ops["change_pin"] = [this](const json& a) {
            if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
            std::string oldPin = strArg(a, "old"), newPin = strArg(a, "new");
            if (oldPin.empty() || newPin.empty()) return Result::fail("rejected", "Enter your current and new PIN");
            if (newPin.find_first_not_of("0123456789") != std::string::npos)
                return Result::fail("rejected", "The PIN can only contain digits");
            if (mockAccount()) {
                std::string current = acct().value("pin", "1234");
                if (oldPin != current) return Result::fail("wrong_credentials", "Wrong current PIN");
                acct()["pin"] = newPin;
                mock.save();
                return Result::success(json::object());
            }
            HttpRequest req;
            req.method = "PUT";
            req.path = agencyPath("account/pincode");
            req.contentType = "application/json";
            req.body = json{{"pincode", newPin}, {"oldPincode", oldPin}}.dump();
            Result r = api(req, nullptr, true);
            for (auto& c : req.body) c = 0;
            return r;
        };

        // Who to ask for help: Det Digitale Folkebibliotek's support.
        ops["help"] = [](const json&) {
            return Result::success({{"title", "Help with Biblo"},
                                    {"text", "Problems or questions about Biblo? Det Digitale Folkebibliotek's support answers them."},
                                    {"url", "https://detdigitalefolkebibliotek.atlassian.net/servicedesk/customer/portal/210"},
                                    {"status", "https://www.was.digst.dk/app-mit-biblo"}});
        };

        ops["mock_reset"] = [this](const json&) {
            mock.reset();
            return Result::success(json::object());
        };

        // Patron operations take an optional `account` (an id from
        // "accounts"); without one they act as the active account. Loans and
        // reservations default to everyone's, each item tagged with its
        // account, which is what a shared device shows.
        for (const char* name : {"account", "favorites", "borrow", "return", "reserve", "read_loan",
                                 "cancel_reservation", "favorite", "mock_reset", "messages", "message_seen",
                                 "delete_messages", "fees", "renew", "convert_reservation", "update_contact",
                                 "change_pin"}) {
            auto inner = ops[name];
            ops[name] = [this, inner](const json& a) {
                return asAccount(strArg(a, "account"), [&]() { return inner(a); });
            };
        }
        for (const char* name : {"loans", "reservations"}) {
            auto inner = ops[name];
            ops[name] = [this, inner, name](const json& a) {
                Result r = forAccounts(a, [&]() { return inner(a); });
                if (r.ok && std::string(name) == "loans")
                    std::sort(r.data.begin(), r.data.end(), [](const json& x, const json& y) {
                        return x["dueDate"].get<int64_t>() < y["dueDate"].get<int64_t>();
                    });
                return r;
            };
        }
    }

    // Trade login.bib.dk's authorization code for Biblo tokens, and add (or
    // refresh) that person on the device.
    Result exchangeCode(const std::string& code, const std::string& agency, const std::string& card) {
        HttpRequest req;
        req.method = "POST";
        req.path = "v1/auth/login";
        req.contentType = "application/x-www-form-urlencoded";
        req.body = formEncode({{"code", code}, {"redirect_uri", kRedirectUri}});
        json tok;
        Result r = toResult(sendAuth(req), &tok);
        if (!r.ok) return r;
        // The same card at the same library again replaces its old session.
        std::string id;
        for (const auto& acc : visibleAccounts())
            if (!card.empty() && str(acc, "agencyId") == agency && str(acc, "card") == card) id = str(acc, "id");
        if (id.empty()) id = randomHex(8);
        activate(json{{"id", id}, {"mock", false}, {"agencyId", agency}, {"card", card}});
        storeTokens(tok);
        json acc;
        if (get(agencyPath("account"), {}, acc, true).ok) {
            session["name"] = str(acc["data"], "name");
            saveSession();
        }
        return ops["session"](json::object());
    }

    static constexpr int kBlueMax = 30;  // always-available titles at a time (Biblo's own rule)

    json recentSearches() {
        if (cfg.stateDir.empty()) return json::array();
        json j = json::parse(readFile(cfg.stateDir + "/recent-searches.json"), nullptr, false);
        return j.is_array() ? j : json::array();
    }

    void rememberSearch(const std::string& q) {
        if (cfg.stateDir.empty()) return;
        json list = json::array({q});
        for (const auto& old : recentSearches())
            if (old != q && list.size() < 8) list.push_back(old);
        writeFileAtomic(cfg.stateDir + "/recent-searches.json", list.dump() + "\n", true);
    }

    Result patronGet(const std::string& rest, json& out) {
        if (!signedIn()) return Result::fail("unauthorized", "Sign in to see this");
        if (mockAccount()) {
            out = acct().value(rest == "account/loans" ? "loans" : "reservations", json::array());
            return Result::success(nullptr);
        }
        json raw;
        Result r = get(agencyPath(rest), {}, raw, true);
        if (r.ok) out = raw.value("data", json::array());
        return r;
    }

    Result accountRaw(json& acc, json& quotas, json& loans, json& resv) {
        if (mockAccount()) {
            acc = {{"name", acct().value("name", "Reader")}};
            if (acct().contains("email")) acc["email"] = acct()["email"];
            if (acct().contains("phoneNumber")) acc["phoneNumber"] = acct()["phoneNumber"];
            quotas = quotaSummary();
            loans = acct().value("loans", json::array());
            resv = acct().value("reservations", json::array());
            return Result::success(nullptr);
        }
        json raw;
        Result r = get(agencyPath("account"), {}, raw, true);
        if (!r.ok) return r;
        acc = raw.value("data", json::object());
        if (get(agencyPath("account/quotas"), {}, raw, true).ok) quotas = raw.value("data", json::object());
        patronGet("account/loans", loans);
        patronGet("account/reservations", resv);
        return Result::success(nullptr);
    }
};

Client::Client(Config cfg) : impl_(new Impl(std::move(cfg))) {}
Client::~Client() { delete impl_; }

Result Client::call(const std::string& name, const json& args) {
    auto it = impl_->ops.find(name);
    if (it == impl_->ops.end()) return Result::fail("unknown_operation", "No operation named " + name);
    try {
        return it->second(args.is_object() ? args : json::object());
    } catch (const std::exception& e) {
        return Result::fail("internal", e.what());
    }
}

std::vector<std::string> Client::operations() const {
    std::vector<std::string> out;
    for (const auto& [k, v] : impl_->ops) out.push_back(k);
    return out;
}

bool Client::loanResource(const std::string& reader, const std::string& path,
                          std::string& bytes, std::string& mediaType) {
#ifdef BIBLO_LOAN_READER
    const json args = {{"reader", reader}};
    try {
        if (impl_->readerActive(args) && impl_->reader->resource(path, bytes, mediaType) &&
            impl_->readerActive(args)) return true;
    } catch (const std::exception&) {
        // Malformed resources must not escape the reader boundary.
    }
    if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size());
#else
    (void)reader;
    (void)path;
#endif
    bytes.clear();
    mediaType.clear();
    return false;
}

bool Client::signedIn() const { return impl_->signedIn(); }

}  // namespace biblo
