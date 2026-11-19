// Everyone signed in on the device: the account store, switching, tokens,
// and the session operations.
#include <cctype>

#include "appid.h"
#include "impl.h"
#include "normalize.h"
#include "sha256.h"

namespace biblo::detail {

std::string maskCard(const std::string& card) {
    // Hide the last four digits and show the rest. For a 10-digit CPR number
    // that leaves the birth date, the way Danish services print one.
    if (card.size() <= 4) return "••••";
    std::string head = card.substr(0, card.size() - 4);
    bool cpr = card.size() == 10 && card.find_first_not_of("0123456789") == std::string::npos;
    return head + (cpr ? "-" : "") + "••••";
}

// A random value kept in <stateDir>/<name> (0600), created on first use;
// without a state directory, a fresh one per Client.
std::string ClientImpl::stateSecret(const std::string& name, size_t len) {
    std::string v = cfg.stateDir.empty() ? "" : readFile(cfg.stateDir + "/" + name);
    while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
    if (v.size() >= 10) return v;
    v = randomHex(len);
    if (!cfg.stateDir.empty()) writeFileAtomic(cfg.stateDir + "/" + name, v + "\n", true);
    return v;
}

// Accounts of the other kind (demo vs live) are kept but never shown, so a
// demo sign-in can't leak into a live run or the other way round.
std::vector<json> ClientImpl::visibleAccounts() const {
    std::vector<json> out;
    for (const auto& a : arr(store, "accounts"))
        if (flagOr(a, "mock", false) == mockAccount()) out.push_back(a);
    return out;
}

json ClientImpl::findAccount(const std::string& id) const {
    for (const auto& a : visibleAccounts())
        if (str(a, "id") == id) return a;
    return json();
}

// Identifies a card without storing it: HMAC-SHA-256 under this
// installation's key. The masked card ("010190-••••") is only for display;
// two CPR numbers with the same birth date share it.
std::string ClientImpl::cardHash(const std::string& agency, const std::string& card) const {
    return toHex(hmacSha256(cardKey, agency + "\n" + card));
}

// The stored account for this card at this library, or null. An account
// saved before cardHash existed is matched on its masked card; the caller
// then stores the hash.
json ClientImpl::findCard(const std::string& agency, const std::string& card) const {
    if (card.empty()) return json();
    std::string hash = cardHash(agency, card);
    for (const auto& acc : visibleAccounts())
        if (str(acc, "agencyId") == agency && str(acc, "cardHash") == hash) return acc;
    for (const auto& acc : visibleAccounts())
        if (str(acc, "agencyId") == agency && str(acc, "cardHash").empty() && str(acc, "card") == maskCard(card))
            return acc;
    return json();
}

void ClientImpl::activate(const json& account) {
    session = account.is_object() ? account : json::object();
    mock.use(str(session, "id"), session.contains("seed") ? str(session, "seed") : "");
}

void ClientImpl::loadSession() {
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

// Another process (a terminal `biblo-mcp login`, a second front end) may
// have changed accounts.json since it was read; pick that up.
void ClientImpl::syncSession() {
    if (cfg.stateDir.empty()) return;
    if (fileStamp(storePath()) == storeStamp) return;
    browseAgency.clear();
    store = {{"accounts", json::array()}};
    loadSession();
}

// Read-modify-write under an exclusive lock: this process's changes (the
// active account, accounts signed out here, browseAgency) are applied to
// what is on disk now, so accounts another process added survive.
void ClientImpl::saveSession() {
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

void ClientImpl::removeAccount(const std::string& id) {
    json keep = json::array();
    for (const auto& a : store["accounts"])
        if (str(a, "id") != id) keep.push_back(a);
    store["accounts"] = keep;
    if (str(store, "active") == id) store.erase("active");
    removed.insert(id);
}

bool ClientImpl::signedIn() const {
    if (session.empty()) return false;
    if (mockAccount()) return flagOr(session, "signedIn", false);
    return !str(session, "accessToken").empty();
}

std::string ClientImpl::agencyId() const {
    std::string a = str(session, "agencyId");
    if (!a.empty()) return a;
    if (!browseAgency.empty()) return browseAgency;
    return cfg.agencyId;
}

// Run fn as another account, then switch back. The active account does not
// change; tokens the other account refreshes along the way are kept.
Result ClientImpl::asAccount(const std::string& id, const std::function<Result()>& fn) {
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
    bool changed = session != other;
    if (changed) saveSession();
    activate(saved);
    if (changed) saveSession();
    return r;
}

json ClientImpl::accountTag() const { return {{"id", str(session, "id")}, {"name", str(session, "name")}}; }

// Run a list operation for every account (or one), tagging each item. One
// account failing (expired, network) does not hide the others' items: the
// result is then ok with code "partial", `error` naming who is missing.
// Only when every account fails is the first error returned.
Result ClientImpl::forAccounts(const json& args, const std::function<Result()>& fn) {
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

Result ClientImpl::refreshIfNeeded() {
    if (mockAccount() || str(session, "refreshToken").empty()) return Result::success(nullptr);
    if (num(session, "expiresAt", 0) > now() + 300) return Result::success(nullptr);
    return refresh();
}

// Trade the refresh token for new tokens. A 400/401 means the library no
// longer accepts this person's session: sign just them out (anyone else on
// the device stays) and answer "unauthorized". Any other failure (network,
// server) is passed through and the session kept.
Result ClientImpl::refresh() {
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

void ClientImpl::storeTokens(const json& tok) {
    session["accessToken"] = str(tok, "access_token");
    std::string rt = str(tok, "refresh_token");
    if (!rt.empty()) session["refreshToken"] = rt;
    session["expiresAt"] = now() + num(tok, "expires_in", 3600);
    session["mock"] = false;
    saveSession();
}

// Trade login.bib.dk's authorization code for Biblo tokens, and add (or
// refresh) that person on the device. `card` is the full card number, or ""
// when unknown (login_code); it is kept only masked and as cardHash.
Result ClientImpl::exchangeCode(const std::string& code, const std::string& agency, const std::string& card) {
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
    return run("session", json::object());
}

json ClientImpl::recentSearches() {
    if (cfg.stateDir.empty()) return json::array();
    json j = json::parse(readFile(cfg.stateDir + "/recent-searches.json"), nullptr, false);
    return j.is_array() ? j : json::array();
}

void ClientImpl::rememberSearch(const std::string& q) {
    if (cfg.stateDir.empty()) return;
    json list = json::array({q});
    for (const auto& old : recentSearches())
        if (old != q && list.size() < 8) list.push_back(old);
    writeFileAtomic(cfg.stateDir + "/recent-searches.json", list.dump() + "\n", true);
}

void ClientImpl::registerSessionOps() {
    define("session", [this](const json&) {
        json out{{"signedIn", signedIn()}, {"agencyId", agencyId()}, {"mock", cfg.mock},
                 {"canBorrow", true}, {"canReturn", backend->canReturn()},
                 {"accounts", visibleAccounts().size()}};
        if (signedIn()) {
            out["id"] = str(session, "id");
            out["name"] = str(session, "name");
            out["card"] = str(session, "card");
        }
        return Result::success(out);
    });

    define("accounts", [this](const json&) {
        json out = json::array();
        for (const auto& a : visibleAccounts())
            out.push_back({{"id", str(a, "id")}, {"name", str(a, "name")}, {"card", str(a, "card")},
                           {"agencyId", str(a, "agencyId")}, {"active", str(a, "id") == str(session, "id")}});
        return Result::success(out);
    });

    define("switch_account", [this](const json& a) {
        json acc = findAccount(strArg(a, "id"));
        if (acc.is_null()) return Result::fail("not_found", "No such account on this device");
        closeReader();
        activate(acc);
        saveSession();
        return run("session", json::object());
    });

    define("set_agency", [this](const json& a) {
        std::string id = strArg(a, "agency");
        if (id.empty()) return Result::fail("rejected", "No library given");
        // Signed in, browsing follows the active card's library; the choice
        // here is for the next sign-in.
        browseAgency = id;
        cfg.agencyId = id;
        saveSession();
        return Result::success({{"agencyId", id}});
    });

    define("login", [this](const json& a) {
        std::string card = strArg(a, "card"), pin = strArg(a, "pin");
        std::string agency = strArg(a, "agency");
        if (agency.empty()) agency = agencyId();
        if (agency.empty()) return needAgency();
        if (card.empty() || pin.empty()) return Result::fail("rejected", "Enter your card number and PIN");
        return backend->login(card, pin, agency);
    });

    define("login_url", [this](const json& a) {
        std::string agency = strArg(a, "agency");
        if (agency.empty()) agency = agencyId();
        if (agency.empty()) return needAgency();
        std::string url = std::string(kLoginBase) + "/oauth/authorize?" +
                          formEncode({{"response_type", "code"}, {"client_id", kClientId},
                                      {"redirect_uri", kRedirectUri}, {"force_login", "1"},
                                      {"agency", agency}});
        return Result::success({{"url", url}, {"redirectUri", kRedirectUri}});
    });

    define("login_code", [this](const json& a) {
        std::string code = strArg(a, "code");
        if (code.empty()) return Result::fail("rejected", "No authorization code");
        std::string agency = strArg(a, "agency");
        if (agency.empty()) agency = agencyId();
        return exchangeCode(code, agency, "");
    });

    // Signs out one account (default: the active one); the next one left
    // becomes active.
    define("logout", [this](const json& a) {
        std::string id = strArg(a, "account");
        if (id.empty()) id = str(session, "id");
        if (id.empty()) return Result::success(json::object());
        discardAccountLoans(id);
        asAccount(id, [&]() {
            backend->signOut();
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
        return run("session", json::object());
    });
}

}  // namespace biblo::detail
