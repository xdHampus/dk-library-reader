#include <unistd.h>

#include <cstdlib>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <functional>
#include <map>
#include <random>
#include <set>

#include "appid.h"
#include "biblo/biblo.h"
#include "client_access.h"
#include "http.h"
#include "mock.h"
#include "normalize.h"
#include "sha256.h"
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

// Random hex digits from the OS entropy source (std::random_device reads
// getrandom/urandom on Linux). No shared generator state, so this is safe
// from any thread.
std::string randomHex(size_t n) {
    static const char* hex = "0123456789abcdef";
    std::random_device rd;
    std::string s;
    while (s.size() < n) {
        uint32_t v = rd();
        for (int i = 0; i < 8 && s.size() < n; ++i, v >>= 4) s.push_back(hex[v & 15]);
    }
    return s;
}

int intArg(const json& args, const char* key, int dflt) {
    auto it = args.find(key);
    if (it == args.end()) return dflt;
    if (it->is_number()) {
        double d = it->get<double>();
        if (!(d > -1e9 && d < 1e9)) return dflt;  // also NaN
        return static_cast<int>(d);
    }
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

// A server-supplied identifier as a file name: only [A-Za-z0-9._-], no
// leading dot, at most 100 characters. "" when nothing usable remains.
std::string safeFileName(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= 100) break;
        bool ok = std::isalnum(c) || c == '.' || c == '_' || c == '-';
        out.push_back(ok ? static_cast<char>(c) : '_');
    }
    while (!out.empty() && out[0] == '.') out.erase(0, 1);
    if (out.find_first_not_of("_") == std::string::npos) return "";
    return out;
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
    auto hash = u.find('#');
    if (hash != std::string::npos) u.erase(hash);
    auto q = u.find('?');
    path = u.substr(0, q);
    if (q != std::string::npos) query = parseQuery(u.substr(q + 1));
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
    // card, cardHash, name, mock, seed, signedIn | accessToken, refreshToken, expiresAt} ] }.
    json store = {{"accounts", json::array()}};
    json session = json::object();  // working copy of the active account; empty when nobody is
    std::string browseAgency;       // the library browsed while signed out
    std::string installationId;
    std::string cardKey;            // per-installation key for cardHash
    FileStamp storeStamp;           // accounts.json as last read or written
    std::set<std::string> removed;  // accounts signed out here, not yet saved
    struct Cached { int64_t at; std::string body; };
    std::map<std::string, Cached> cache;
    static constexpr size_t kCacheMax = 200;
    std::map<std::string, std::function<Result(const json&)>> ops;
    Transport transport;            // the network; tests substitute a fake

    explicit Impl(Config c)
        : cfg(std::move(c)), mock(cfg.mockDir, cfg.stateDir) {
        http.baseUrl = cfg.baseUrl;
        http.caBundle = cfg.caBundle;
        http.userAgent = cfg.userAgent.empty() ? std::string("biblo-ereader/") + version() : cfg.userAgent;
        transport = [this](const HttpRequest& req) { return send(http, req); };
        installationId = stateSecret("installation-id", 32);
        cardKey = stateSecret("card-key", 64);
        loadSession();
        registerOps();
    }

    // A random value kept in <stateDir>/<name> (0600), created on first use;
    // without a state directory, a fresh one per Client.
    std::string stateSecret(const std::string& name, size_t len) {
        std::string v = cfg.stateDir.empty() ? "" : readFile(cfg.stateDir + "/" + name);
        while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
        if (v.size() >= 10) return v;
        v = randomHex(len);
        if (!cfg.stateDir.empty()) writeFileAtomic(cfg.stateDir + "/" + name, v + "\n", true);
        return v;
    }

    bool mockAll() const { return cfg.mock == "all"; }
    bool mockAccount() const { return cfg.mock == "all" || cfg.mock == "account"; }

    // ------------------------------------------------------------ session

    // Accounts of the other kind (demo vs live) are kept but never shown, so a
    // demo sign-in can't leak into a live run or the other way round.
    std::vector<json> visibleAccounts() const {
        std::vector<json> out;
        for (const auto& a : arr(store, "accounts"))
            if (flagOr(a, "mock", false) == mockAccount()) out.push_back(a);
        return out;
    }

    json findAccount(const std::string& id) const {
        for (const auto& a : visibleAccounts())
            if (str(a, "id") == id) return a;
        return json();
    }

    // Identifies a card without storing it: HMAC-SHA-256 under this
    // installation's key. The masked card ("010190-••••") is only for
    // display; two CPR numbers with the same birth date share it.
    std::string cardHash(const std::string& agency, const std::string& card) const {
        return toHex(hmacSha256(cardKey, agency + "\n" + card));
    }

    // The stored account for this card at this library, or null. An account
    // saved before cardHash existed is matched on its masked card; the caller
    // then stores the hash.
    json findCard(const std::string& agency, const std::string& card) const {
        if (card.empty()) return json();
        std::string hash = cardHash(agency, card);
        for (const auto& acc : visibleAccounts())
            if (str(acc, "agencyId") == agency && str(acc, "cardHash") == hash) return acc;
        for (const auto& acc : visibleAccounts())
            if (str(acc, "agencyId") == agency && str(acc, "cardHash").empty() && str(acc, "card") == maskCard(card))
                return acc;
        return json();
    }

    void activate(const json& account) {
        session = account.is_object() ? account : json::object();
        mock.use(str(session, "id"), session.contains("seed") ? str(session, "seed") : "");
    }

    std::string storePath() const { return cfg.stateDir + "/accounts.json"; }

    void loadSession() {
        if (cfg.stateDir.empty()) return;
        storeStamp = fileStamp(storePath());
        json j = json::parse(readFile(storePath()), nullptr, false);
        if (j.is_object()) {
            store = j;
        } else {
            // One-account state from before accounts.json.
            json old = json::parse(readFile(cfg.stateDir + "/session.json"), nullptr, false);
            if (old.is_object()) {
                browseAgency = str(old, "agencyId");
                if (flagOr(old, "signedIn", false) || !str(old, "accessToken").empty()) {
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

    // Another process (a terminal `biblo-mcp login`, a second front end)
    // may have changed accounts.json since it was read; pick that up.
    void syncSession() {
        if (cfg.stateDir.empty()) return;
        if (fileStamp(storePath()) == storeStamp) return;
        browseAgency.clear();
        store = {{"accounts", json::array()}};
        loadSession();
    }

    // Read-modify-write under an exclusive lock: this process's changes (the
    // active account, accounts signed out here, browseAgency) are applied to
    // what is on disk now, so accounts another process added survive.
    void saveSession() {
        FileLock lock(cfg.stateDir.empty() ? "" : cfg.stateDir + "/accounts.lock");
        json base = store;
        if (!cfg.stateDir.empty()) {
            json disk = json::parse(readFile(storePath()), nullptr, false);
            if (disk.is_object()) base = disk;
        }
        if (!base.contains("accounts") || !base["accounts"].is_array()) base["accounts"] = json::array();
        json keep = json::array();
        for (const auto& a : base["accounts"])
            if (!removed.count(str(a, "id"))) keep.push_back(a);
        base["accounts"] = keep;
        if (removed.count(str(base, "active"))) base.erase("active");
        removed.clear();
        std::string id = str(session, "id");
        if (!id.empty()) {
            bool found = false;
            for (auto& a : base["accounts"])
                if (str(a, "id") == id) { a = session; found = true; }
            if (!found) base["accounts"].push_back(session);
            base["active"] = id;
        }
        base["browseAgency"] = browseAgency;
        store = base;
        if (cfg.stateDir.empty()) return;
        writeFileAtomic(storePath(), store.dump(1) + "\n", true);
        storeStamp = fileStamp(storePath());
        std::remove((cfg.stateDir + "/session.json").c_str());
    }

    void removeAccount(const std::string& id) {
        json keep = json::array();
        for (const auto& a : store["accounts"])
            if (str(a, "id") != id) keep.push_back(a);
        store["accounts"] = keep;
        if (str(store, "active") == id) store.erase("active");
        removed.insert(id);
    }

    bool signedIn() const {
        if (session.empty()) return false;
        if (mockAccount()) return flagOr(session, "signedIn", false);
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
        if (session.empty() || str(session, "id") != id) {
            // fn signed the other account out (its session expired).
            activate(saved);
            saveSession();
            return r;
        }
        // Keep any token refresh, but leave the device's active account alone.
        bool changed = session != other;
        if (changed) saveSession();
        activate(saved);
        if (changed) saveSession();
        return r;
    }

    json accountTag() const { return {{"id", str(session, "id")}, {"name", str(session, "name")}}; }

    // Run a list operation for every account (or one), tagging each item.
    // One account failing (expired, network) does not hide the others'
    // items: the result is then ok with code "partial", `error` naming who
    // is missing. Only when every account fails is the first error returned.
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
        Result firstError;
        std::vector<std::string> failed;
        size_t good = 0;
        for (const auto& acc : visibleAccounts()) {
            Result r = asAccount(str(acc, "id"), [&]() {
                Result one = fn();
                if (one.ok) for (auto& item : one.data) item["account"] = accountTag();
                return one;
            });
            if (!r.ok) {
                if (failed.empty()) firstError = r;
                std::string name = str(acc, "name");
                failed.push_back((name.empty() ? str(acc, "card") : name) + " (" + r.error + ")");
                continue;
            }
            ++good;
            for (auto& item : r.data) all.push_back(item);
        }
        if (good == 0 && !failed.empty()) return firstError;
        Result out = Result::success(all);
        if (!failed.empty()) {
            out.code = "partial";
            out.error = "Could not load everyone's: ";
            for (size_t i = 0; i < failed.size(); ++i) out.error += (i ? "; " : "") + failed[i];
        }
        return out;
    }

    // ------------------------------------------------------------ transport

    Result toResult(const HttpResponse& r, json* raw) {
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

    Result refreshIfNeeded() {
        if (mockAccount() || str(session, "refreshToken").empty()) return Result::success(nullptr);
        if (num(session, "expiresAt", 0) > now() + 300) return Result::success(nullptr);
        return refresh();
    }

    // Trade the refresh token for new tokens. A 400/401 means the library no
    // longer accepts this person's session: sign just them out (anyone else
    // on the device stays) and answer "unauthorized". Any other failure
    // (network, server) is passed through and the session kept.
    Result refresh() {
        HttpRequest req;
        req.method = "POST";
        req.path = "v1/auth/token-refresh";
        req.contentType = "application/x-www-form-urlencoded";
        req.body = formEncode({{"refresh_token", str(session, "refreshToken")}});
        HttpResponse r = sendAuth(req);
        json tok;
        Result res = toResult(r, &tok);
        if (res.ok && str(tok, "access_token").empty())
            res = Result::fail("server", "The library sent no access token", r.status);
        if (!res.ok) {
            if (r.status == 400 || r.status == 401) {
                removeAccount(str(session, "id"));
                auto rest = visibleAccounts();
                activate(rest.empty() ? json() : rest.front());
                saveSession();
                return Result::fail("unauthorized", "Your session expired. Sign in again.", r.status);
            }
            return res;
        }
        storeTokens(tok);
        return res;
    }

    void storeTokens(const json& tok) {
        session["accessToken"] = str(tok, "access_token");
        std::string rt = str(tok, "refresh_token");
        if (!rt.empty()) session["refreshToken"] = rt;
        session["expiresAt"] = now() + num(tok, "expires_in", 3600);
        session["mock"] = false;
        saveSession();
    }

    void appHeaders(HttpRequest& req) {
        req.headers["x-app"] = kAppHeader;
        req.headers["x-app-type"] = kAppType;
        req.headers["x-installation-id"] = installationId;
        req.headers["x-api-key"] = kApiKey;
    }

    // mock = "all" never touches the network.
    HttpResponse transmit(const HttpRequest& req) {
        if (mockAll()) return {0, "", "Offline demo mode: " + req.method + " " + req.path + " is not available"};
        return transport(req);
    }

    // The v1/auth/* client: HTTP Basic with the app's OAuth client.
    HttpResponse sendAuth(HttpRequest& req) {
        appHeaders(req);
        req.basicAuth = {kClientId, kClientSecret};
        return transmit(req);
    }

    // One API exchange: mock, cache, then network. `raw` gets the parsed body.
    Result api(HttpRequest req, json* raw, bool needsAuth = false) {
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

    // The anonymous-GET cache: ten minutes, at most kCacheMax entries
    // (expired ones go first, then the oldest).
    void remember(const std::string& key, const std::string& body) {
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

    // Samples go to <stateDir>/samples; without a state directory, to a
    // per-user cache directory (never a shared, predictable /tmp path).
    std::string sampleDir() const {
        std::string dir;
        if (!cfg.stateDir.empty()) dir = cfg.stateDir + "/samples";
        else if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) dir = std::string(xdg) + "/biblo/samples";
        else if (const char* home = std::getenv("HOME"); home && *home) dir = std::string(home) + "/.cache/biblo/samples";
        else dir = "/tmp/biblo-samples-" + std::to_string(::getuid());
        return ensurePrivateDir(dir) ? dir : "";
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
            if (!getUrl(str(field(el, "link"), "url"), hydrated).ok) continue;
            const json d = obj(hydrated, "data");
            json items = detail::works(arr(d, "workResult"));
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
        const json d = obj(raw, "data");
        json out{{"title", str(d, "title")}, {"subtitle", str(d, "subtitle")},
                 {"shelves", hydrateShelves(arr(d, "elements"), max)}};
        return Result::success(out);
    }

    Result knownPage(const char* which, int max) {
        if (agencyId().empty()) return needAgency();
        json raw;
        Result r = get(agencyPath("content/known-pages"), {}, raw);
        if (!r.ok) return r;
        const json known = obj(field(raw, "data"), which);
        std::string url = str(known, "url");
        if (url.empty()) return Result::fail("not_found", "This library has no such page");
        Result p = page(url, max);
        if (p.ok && str(p.data, "title").empty()) p.data["title"] = str(known, "title");
        return p;
    }

    // ------------------------------------------------------------ mock account

    json& acct() { return mock.account(); }

    // A list in the demo patron's state, made an array if it is anything else.
    json& acctList(const char* key) {
        json& v = acct()[key];
        if (!v.is_array()) v = json::array();
        return v;
    }

    json quotaTotals() {
        json q = obj(acct(), "quotas");
        if (!q["totalLoanQuotas"].is_object()) q["totalLoanQuotas"] = {{"ebook", 4}, {"audiobook", 4}};
        if (!q["totalReservationQuotas"].is_object()) q["totalReservationQuotas"] = {{"ebook", 3}, {"audiobook", 3}};
        return q;
    }

    json quotaSummary() {
        json q = quotaTotals();
        std::map<std::string, int64_t> used, usedRes;
        for (const auto& l : arr(acct(), "loans")) {
            const json& rec = field(l, "record");
            if (flag(rec, "blueTitle")) continue;  // outside the quota
            ++used[formatOf(obj(rec, "materialType"))];
        }
        for (const auto& r : arr(acct(), "reservations"))
            ++usedRes[formatOf(obj(field(r, "details"), "materialType"))];
        json out = q;
        out["remainingLoanQuotas"] = json::object();
        out["remainingReservationQuotas"] = json::object();
        for (const char* f : {"ebook", "audiobook"}) {
            out["remainingLoanQuotas"][f] = num(q["totalLoanQuotas"], f, 0) - used[f];
            out["remainingReservationQuotas"][f] = num(q["totalReservationQuotas"], f, 0) - usedRes[f];
        }
        return out;
    }

    // Raw WorkDto plus the manifestation to act on: the e-book, or with
    // `want` = "audiobook" the audiobook. Without either, the first one.
    Result rawWork(const std::string& id, json& work, json& record, const std::string& want = "") {
        json raw;
        Result r = get(agencyPath("works/" + id), {}, raw);
        if (!r.ok) return r;
        work = obj(raw, "data");
        const json vars = arr(work, "variations");
        record = json();
        std::string fmt = want.empty() ? "ebook" : want;
        for (const auto& v : vars)
            if (formatOf(obj(v, "materialType")) == fmt) { record = v; break; }
        if (record.is_null() && !want.empty())
            return Result::fail("not_found", want == "audiobook" ? "This title has no audiobook" : "This title has no e-book");
        if (record.is_null() && !vars.empty()) record = vars[0];
        if (record.is_null()) return Result::fail("not_found", "This title has no edition to borrow");
        return Result::success(nullptr);
    }

    json recordStub(const json& work, const json& rec) {
        json creators = arr(work, "creators");
        json out{{"recordId", str(rec, "recordId")},
                 {"workId", str(work, "id")},
                 {"title", str(work, "title")},
                 {"materialType", obj(rec, "materialType")},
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
        std::string recordId = str(rec, "recordId");
        std::string fmt = formatOf(obj(rec, "materialType"));
        for (const auto& l : loans) {
            const json& lr = obj(l, "record");
            if (!recordId.empty() && str(lr, "recordId") == recordId) return true;
            if (str(lr, "workId") != workId) continue;
            if (!lr.contains("materialType") || formatOf(field(lr, "materialType")) == fmt) return true;
        }
        return false;
    }

    Result mockBorrow(const json& args) {
        std::string id = strArg(args, "id");
        if (id.empty()) return Result::fail("rejected", "No title given");
        json work, rec;
        Result r = rawWork(id, work, rec, formatArg(args));
        if (!r.ok) return r;
        if (hasLoan(arr(acct(), "loans"), id, rec))
            return Result::fail("already_loaned", "You already have this on loan");
        std::string fmt = formatOf(obj(rec, "materialType"));
        bool blue = flag(rec, "blueTitle");
        if (blue) {
            int blueLoans = 0;
            for (const auto& l : arr(acct(), "loans"))
                if (flag(field(l, "record"), "blueTitle")) ++blueLoans;
            if (blueLoans >= kBlueMax)
                return Result::fail("quota", "You can have at most 30 always-available titles at a time");
        }
        json q = quotaSummary();
        if (!blue && num(field(q, "remainingLoanQuotas"), fmt.c_str(), 0) <= 0)
            return Result::fail("quota", "You have used all your " + std::string(fmt == "audiobook" ? "audiobook" : "ebook") +
                                         " loans for now");
        int days = num(acct(), "loanDays", 30);
        json loanDto{{"id", "mock-" + randomHex(12)},
                     {"loanDate", isoTime(now())},
                     {"dueDate", isoTime(now() + int64_t(days) * 86400)},
                     {"isRenewable", false},
                     {"record", recordStub(work, rec)}};
        acctList("loans").push_back(loanDto);
        // Borrowing a reserved title consumes the reservation.
        json keep = json::array();
        for (const auto& res : arr(acct(), "reservations"))
            if (str(field(res, "details"), "workId") != id) keep.push_back(res);
        acct()["reservations"] = keep;
        mock.save();
        return Result::success(loan(loanDto));
    }

    Result mockReturn(const json& args) {
        std::string id = strArg(args, "loanId");
        json keep = json::array();
        bool found = false;
        for (const auto& l : arr(acct(), "loans")) {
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
        for (const auto& r : arr(acct(), "reservations"))
            if (str(field(r, "details"), "workId") == id) return Result::fail("already_reserved", "You have already reserved this");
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
        acctList("reservations").push_back(resv);
        mock.save();
        return Result::success(reservation(resv));
    }

    Result mockCancel(const json& args) {
        std::string id = strArg(args, "reservationId");
        json keep = json::array();
        for (const auto& r : arr(acct(), "reservations"))
            if (str(r, "id") != id) keep.push_back(r);
        acct()["reservations"] = keep;
        mock.save();
        return Result::success(json::object());
    }

    Result mockFavorite(const json& args, bool on) {
        std::string id = strArg(args, "id");
        json favs = arr(acct(), "favorites");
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

        // Card + PIN. Live, this walks login.bib.dk's library form (weblogin.cpp)
        // and exchanges the code; demo patrons sign in with any card and PIN.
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
                return exchangeCode(web.code, agency, card);
            }
            // The same card again just switches to it.
            json known = findCard(agency, card);
            if (!known.is_null()) {
                activate(known);
                session["cardHash"] = cardHash(agency, card);
                saveSession();
                return ops["session"](json::object());
            }
            // Demo patrons: the first starts from account.json, the second
            // from account-2.json, later ones empty.
            size_t n = visibleAccounts().size();
            std::string seed = n == 0 ? "account.json" : n == 1 ? "account-2.json" : "";
            json acc = {{"id", randomHex(8)}, {"signedIn", true}, {"mock", true}, {"agencyId", agency},
                        {"card", maskCard(card)}, {"cardHash", cardHash(agency, card)}, {"seed", seed}};
            activate(acc);
            session["name"] = [&] { std::string n0 = str(acct(), "name"); return n0.empty() ? "Reader " + std::to_string(n + 1) : n0; }();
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
            for (const auto& a : arr(raw, "data")) out.push_back(agency(a));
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
            json out = agency(obj(raw, "data"));
            json cfgRaw;
            if (get("v1/agencies/" + id + "/configuration", {}, cfgRaw).ok) {
                const json& d = field(cfgRaw, "data");
                const json& days = field(field(d, "loans"), "digitalLoanDuration");
                if (days.is_number()) out["loanDays"] = days;
                std::string logo = str(field(d, "preferences"), "municipalityLogoUrl");
                if (!logo.empty()) out["logo"] = logo;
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
            for (const auto& c : arr(raw, "data")) {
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
            for (const auto& c : arr(raw, "data")) {
                if (str(c, "id") != id) continue;
                json out{{"title", str(c, "title")},
                         {"shelves", hydrateShelves(arr(c, "elements"), intArg(a, "max", 8))}};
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
            const json d = obj(raw, "data");
            return Result::success({{"total", num(d, "hitcount", 0)}, {"offset", offset},
                                    {"items", detail::works(arr(d, "works"))}});
        };

        ops["suggest"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            json raw;
            Result r = get(agencyPath("search/suggest"), {{"q", strArg(a, "query")}}, raw);
            if (!r.ok) return r;
            json out = json::array();
            // "George Orwell (forfatter)" -> label "George Orwell", kind "author",
            // and the search the app would run: query + type from the url.
            for (const auto& l : arr(raw, "data")) {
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
            json w = workFull(obj(raw, "data"), arr(status, "data"));
            // The title exists, but not for this municipality's patrons.
            if (flagOr(raw, "isExternal", false)) w["external"] = true;
            // The patron's own relationship to the title.
            // Loans and reservations from anyone on the device (each tagged
            // with whose it is); want-to-read is the active account's.
            if (signedIn() && !mockAccount()) {
                json favs;
                if (get("v1/user/favorites", {}, favs, true).ok)
                    for (const auto& f : arr(favs, "data"))
                        if (str(f, "id") == id) w["favorite"] = true;
                for (const auto& accEntry : visibleAccounts()) {
                    asAccount(str(accEntry, "id"), [&]() {
                        json list;
                        if (patronGet("account/loans", list).ok)
                            for (const auto& l : list)
                                if (str(field(l, "record"), "workId") == id && !w.contains("loan")) {
                                    w["loan"] = loan(l);
                                    w["loan"]["account"] = accountTag();
                                }
                        if (patronGet("account/reservations", list).ok)
                            for (const auto& res : list)
                                if (str(field(res, "details"), "workId") == id && !w.contains("reservation")) {
                                    w["reservation"] = reservation(res);
                                    w["reservation"]["account"] = accountTag();
                                }
                        return Result::success(nullptr);
                    });
                }
            }
            if (signedIn() && mockAccount()) {
                for (const auto& f : arr(acct(), "favorites"))
                    if (f == id) w["favorite"] = true;
                for (const auto& accEntry : visibleAccounts()) {
                    asAccount(str(accEntry, "id"), [&]() {
                        for (const auto& l : arr(acct(), "loans"))
                            if (str(field(l, "record"), "workId") == id && !w.contains("loan")) {
                                w["loan"] = loan(l);
                                w["loan"]["account"] = accountTag();
                            }
                        for (const auto& res : arr(acct(), "reservations"))
                            if (str(field(res, "details"), "workId") == id && !w.contains("reservation")) {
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
            const json d = field(raw, "data");
            json items = d.is_object() ? detail::works(arr(d, "works")) : detail::works(d);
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
                out["favorites"] = arr(acct(), "favorites").size();
            } else {
                json favs;
                if (get("v1/user/favorites", {}, favs, true).ok) out["favorites"] = arr(favs, "data").size();
            }
            json ag;
            if (get("v1/agencies/" + agencyId(), {}, ag).ok) out["agencyName"] = str(field(ag, "data"), "name");
            json qs = json::array();
            for (const char* kind : {"ebook", "audiobook"}) {
                int total = num(field(quotas, "totalLoanQuotas"), kind, 0);
                int left = num(field(quotas, "remainingLoanQuotas"), kind, 0);
                qs.push_back({{"kind", kind}, {"used", total - left}, {"max", total}});
            }
            out["quotas"] = qs;
            out["reservationMax"] = num(field(quotas, "totalReservationQuotas"), "ebook", 0);
            out["loanDays"] = mockAccount() ? num(acct(), "loanDays", 30) : 30;
            // Always-available titles have their own cap.
            int blueUsed = 0;
            for (const auto& l : loans)
                if (l.contains("record") && flag(field(l, "record"), "blueTitle")) ++blueUsed;
            out["blueUsed"] = blueUsed;
            out["blueMax"] = kBlueMax;
            // Contact details and whether reminders go to them.
            const json email = field(acc, "email");
            if (email.is_object())
                out["email"] = {{"address", str(email, "emailAddress")}, {"notify", flag(email, "receiveNotification")}};
            const json phone = field(acc, "phoneNumber");
            if (phone.is_object())
                out["phone"] = {{"number", str(phone, "phoneNumber")}, {"notify", flag(phone, "receiveNotification")}};
            // Unpaid fees and unread messages, for banners and badges.
            Result fees = ops["fees"](json::object());
            double owed = 0;
            if (fees.ok) for (const auto& f : fees.data) owed += real(f, "amount", 0.0);
            out["feesOutstanding"] = owed;
            Result msgs = ops["messages"](json::object());
            int unread = 0;
            if (msgs.ok) for (const auto& m : msgs.data) if (!flagOr(m, "seen", false)) ++unread;
            out["unreadMessages"] = unread;
            json cfgRaw;
            if (get(agencyPath("configuration"), {}, cfgRaw).ok)
                out["pinLength"] = num(field(field(cfgRaw, "data"), "pincodeRules"), "pinLength", 4);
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
                for (const auto& id : arr(acct(), "favorites")) {
                    json raw;
                    if (id.is_string() && get(agencyPath("works/" + id.get<std::string>()), {}, raw).ok)
                        out.push_back(workFull(obj(raw, "data"), json::array()));
                }
                return Result::success(out);
            }
            json raw;
            Result r = get("v1/user/favorites", {}, raw, true);
            if (!r.ok) return r;
            for (const auto& w : arr(raw, "data")) out.push_back(workFull(w, json::array()));
            return Result::success(out);
        };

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
            return Result::success(loan(obj(raw, "data")));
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
                for (const auto& s2 : arr(status, "data"))
                    if (formatOf(obj(s2, "materialType")) == formatOf(obj(rec, "materialType")) &&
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
            const json d = arr(raw, "data");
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
            bool on = flagOr(a, "on", true);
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
            std::string url = str(obj(raw, "data"), "sampleUrl");
            if (url.empty()) return Result::fail("not_found", "This title has no sample");
            std::string dir = sampleDir();
            if (dir.empty()) return Result::fail("internal", "No private directory to save the sample in");
            std::string name = safeFileName(str(rec, "isbn"));
            if (name.empty()) name = safeFileName(recordId);
            if (name.empty()) name = "sample";
            std::string path = dir + "/" + name + "." + ext;
            if (!fileExists(path)) {
                if (mockAll()) return Result::fail("offline", "Samples are not part of the offline data");
                std::string body;
                std::string err = download(http, url, body);
                if (!err.empty()) return Result::fail("network", "Could not download the sample: " + err);
                if (!writeFileAtomic(path, body)) return Result::fail("internal", "Could not save the sample");
            }
            json creators = arr(work, "creators");
            std::string creator = !creators.empty() && creators[0].is_string() ? creators[0].get<std::string>() : "";
            return Result::success({{"path", path}, {"url", url}, {"format", fmt}, {"title", str(work, "title")},
                                    {"creator", creator}});
        };

        // Search filters (Biblo's "Tilpas"): [{id, name, values: [{key, term}]}].
        // The keys go back into search as { filters = { <id> = {<key>, ...} } }.
        ops["facets"] = [this](const json& a) {
            if (agencyId().empty()) return needAgency();
            json raw;
            Result r = get(agencyPath("search/facets"), {{"q", strArg(a, "query")}, {"valuesLimit", "8"}}, raw);
            if (!r.ok) return r;
            json out = json::array();
            for (const auto& f : arr(field(raw, "data"), "facets")) {
                json values = json::array();
                for (const auto& v : arr(f, "values"))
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
                list = arr(acct(), "messages");
            } else {
                json raw;
                Result r = get("v1/user/messages", {}, raw, true);
                if (!r.ok) return r;
                list = arr(field(raw, "data"), "messages");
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
                for (auto& m : acctList("messages")) if (str(m, "id") == id && m.is_object()) m["seen"] = true;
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
            for (const auto& i : arr(a, "ids")) if (i.is_string()) ids.push_back(i);
            if (mockAccount()) {
                json keep = json::array();
                for (const auto& m : arr(acct(), "messages"))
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
                list = arr(acct(), "fees");
            } else {
                json raw;
                Result r = get(agencyPath("account/fees"), {}, raw, true);
                if (!r.ok) return r;
                list = arr(raw, "data");
            }
            json out = json::array();
            for (const auto& f : list) {
                json fee{{"id", str(f, "feeId")}, {"amount", real(f, "amountInDKK", 0.0)}, {"reason", str(f, "reason")},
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
            for (const auto& i : arr(a, "loanIds")) if (i.is_string()) ids.push_back(i);
            if (!strArg(a, "loanId").empty()) ids.push_back(strArg(a, "loanId"));
            if (ids.empty()) return Result::fail("rejected", "No loan given");
            json out = json::array();
            if (mockAccount()) {
                // All or nothing: check every id before changing any loan.
                json& loans = acctList("loans");
                for (const auto& id : ids) {
                    auto it = std::find_if(loans.begin(), loans.end(), [&](const json& l) { return str(l, "id") == id; });
                    if (it == loans.end()) return Result::fail("not_found", "No such loan");
                    if (!flag(*it, "isRenewable")) return Result::fail("not_renewable", "This loan can't be renewed");
                }
                for (auto& l : loans) {
                    if (std::find(ids.begin(), ids.end(), str(l, "id")) == ids.end()) continue;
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
            for (const auto& x : arr(raw, "data")) out.push_back(loan(obj(x, "loanDetails")));
            return Result::success(out);
        };

        // A reservation that is ready becomes a loan.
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
                            if (str(r, "id") == rid && r.contains("claim") && field(r, "claim").is_object()) claim = str(field(r, "claim"), "id");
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
                for (const auto& x : arr(raw, "data"))
                    if (!flagOr(x, "success", false)) return Result::fail("rejected", "The library couldn't lend it right now");
                return Result::success({{"reservationId", rid}});
            }
            for (const auto& r : arr(acct(), "reservations"))
                if (str(r, "id") == rid) {
                    if (str(r, "state") != "READY_FOR_PICKUP") return Result::fail("rejected", "It isn't your turn yet");
                    return mockBorrow({{"id", str(field(r, "details"), "workId")}, {"fromReservation", true}});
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
                    else acct()["email"] = {{"emailAddress", strArg(a, "email")}, {"receiveNotification", flagOr(a, "emailNotify", true)}};
                } else if (a.contains("emailNotify") && field(acct(), "email").is_object()) {
                    acct()["email"]["receiveNotification"] = flagOr(a, "emailNotify", true);
                }
                if (a.contains("phone")) {
                    if (strArg(a, "phone").empty()) acct().erase("phoneNumber");
                    else acct()["phoneNumber"] = {{"phoneNumber", strArg(a, "phone")}, {"receiveNotification", flagOr(a, "phoneNotify", true)}};
                } else if (a.contains("phoneNotify") && field(acct(), "phoneNumber").is_object()) {
                    acct()["phoneNumber"]["receiveNotification"] = flagOr(a, "phoneNotify", true);
                }
                mock.save();
                return ops["account"](json::object());
            }
            // The server wants the address (or number) with every change,
            // even a reminder toggle, so fill in the current one.
            json current;
            if (get(agencyPath("account"), {}, current, true).ok) current = obj(current, "data");
            const json curEmail = field(current, "email");
            const json curPhone = field(current, "phoneNumber");
            json body = json::object();
            if (a.contains("email") || a.contains("emailNotify")) {
                if (a.contains("email") && strArg(a, "email").empty()) body["email"] = nullptr;
                else {
                    json e = json::object();
                    e["address"] = a.contains("email") ? strArg(a, "email") : str(curEmail, "emailAddress");
                    if (str(e, "address").empty()) return Result::fail("rejected", "There is no email address to change");
                    if (!a.contains("emailNotify") && curEmail.is_object())
                        e["receiveNotification"] = flag(curEmail, "receiveNotification");
                    if (a.contains("emailNotify")) e["receiveNotification"] = flagOr(a, "emailNotify", true);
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
                    if (a.contains("phoneNotify")) p["receiveNotification"] = flagOr(a, "phoneNotify", true);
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
                std::string current = str(acct(), "pin");
                if (current.empty()) current = "1234";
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
            // Best effort only: other copies of the PINs (the caller's, the
            // HTTP stack's, freed heap) are not cleared.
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
        for (const char* name : {"account", "favorites", "borrow", "return", "reserve",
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
    // refresh) that person on the device. `card` is the full card number, or
    // "" when unknown (login_code); it is kept only masked and as cardHash.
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
        json known = findCard(agency, card);
        std::string id = known.is_null() ? randomHex(8) : str(known, "id");
        json acc{{"id", id}, {"mock", false}, {"agencyId", agency}, {"card", card.empty() ? "" : maskCard(card)}};
        if (!card.empty()) acc["cardHash"] = cardHash(agency, card);
        activate(acc);
        storeTokens(tok);
        json raw;
        if (get(agencyPath("account"), {}, raw, true).ok) {
            session["name"] = str(field(raw, "data"), "name");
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
            out = arr(acct(), rest == "account/loans" ? "loans" : "reservations");
            return Result::success(nullptr);
        }
        json raw;
        Result r = get(agencyPath(rest), {}, raw, true);
        if (r.ok) out = arr(raw, "data");
        return r;
    }

    Result accountRaw(json& acc, json& quotas, json& loans, json& resv) {
        if (mockAccount()) {
            acc = {{"name", str(acct(), "name").empty() ? std::string("Reader") : str(acct(), "name")}};
            if (acct().contains("email")) acc["email"] = acct()["email"];
            if (acct().contains("phoneNumber")) acc["phoneNumber"] = acct()["phoneNumber"];
            quotas = quotaSummary();
            loans = arr(acct(), "loans");
            resv = arr(acct(), "reservations");
            return Result::success(nullptr);
        }
        json raw;
        Result r = get(agencyPath("account"), {}, raw, true);
        if (!r.ok) return r;
        acc = obj(raw, "data");
        if (get(agencyPath("account/quotas"), {}, raw, true).ok) quotas = obj(raw, "data");
        patronGet("account/loans", loans);
        patronGet("account/reservations", resv);
        return Result::success(nullptr);
    }
};

Client::Client(Config cfg) : impl_(std::make_unique<Impl>(std::move(cfg))) {}
Client::~Client() = default;

Result Client::call(const std::string& name, const json& args) {
    auto it = impl_->ops.find(name);
    if (it == impl_->ops.end()) return Result::fail("unknown_operation", "No operation named " + name);
    try {
        impl_->syncSession();
        return it->second(args.is_object() ? args : json::object());
    } catch (const std::exception& e) {
        return Result::fail("internal", e.what());
    }
}

std::vector<std::string> Client::operations() const {
    std::vector<std::string> out;
    for (const auto& info : operationInfo())
        if (impl_->ops.count(info.name)) out.push_back(info.name);
    return out;
}

bool Client::signedIn() const { return impl_->signedIn(); }

void detail::ClientAccess::setTransport(Client& c, Transport t) { c.impl_->transport = std::move(t); }

std::vector<std::string> detail::ClientAccess::registered(const Client& c) {
    std::vector<std::string> out;
    for (const auto& [name, fn] : c.impl_->ops) out.push_back(name);
    return out;
}

}  // namespace biblo
