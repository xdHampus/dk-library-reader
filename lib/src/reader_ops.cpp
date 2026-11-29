#include "impl.h"
#include "client_access.h"

#include <algorithm>
#include <cstdlib>
#include <set>

#include "normalize.h"

// The reader-service (WDB) key compiled in from lib/WDB_API_KEY. A standard
// app-level key, not a user secret, so protected reading works out of the box.
#ifndef BIBLO_DEFAULT_WDB_API_KEY
#define BIBLO_DEFAULT_WDB_API_KEY ""
#endif

#ifdef BIBLO_LOAN_READER
#include <openssl/crypto.h>
#include "loan_cache.h"
#endif

namespace biblo::detail {

#ifdef BIBLO_LOAN_READER
namespace {

struct OfflineKey {
    std::string bytes;
    ~OfflineKey() { if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size()); }
};

} // namespace

bool ClientImpl::readerActive(const json& args) {
    if (!reader || strArg(args, "reader") != readerId) return false;
    if (readerUntil <= now() || std::chrono::steady_clock::now() >= readerDeadline ||
        findAccount(readerAccount).is_null()) {
        reader.reset();
        return false;
    }
    return true;
}

bool ClientImpl::offlineReadingEnabled() const {
    return signedIn() && !mockAccount() && !cfg.loanCacheDir.empty() &&
        !offlineKeyDirectory(str(session, "id")).empty();
}

std::string ClientImpl::offlineLoanDir(const std::string& id) const {
    return offlineLoanDirectory(loanAccountDirectory(cfg.loanCacheDir, str(session, "id")), id);
}

std::string ClientImpl::migrateOfflineLoan() {
    const auto account = str(session, "id");
    const auto dir = loanAccountDirectory(cfg.loanCacheDir, account);
    if (!hasOfflineCache(dir)) return {};
    OfflineKey key{offlineAccountKey(offlineKeyDirectory(account), false)};
    auto saved = key.bytes.empty() ? nullptr : loadOfflineLoan(dir, key.bytes);
    if (!saved || str(saved->metadata, "account") != account) return {};
    const auto destination = offlineLoanDir(str(saved->metadata, "loanId"));
    return migrateOfflineCache(dir, destination) ? destination : std::string{};
}

json ClientImpl::savedLoans() {
    json out = json::array();
    if (!offlineReadingEnabled()) return out;
    migrateOfflineLoan();
    const auto account = str(session, "id");
    OfflineKey key{offlineAccountKey(offlineKeyDirectory(account), false)};
    if (key.bytes.empty()) return out;
    for (const auto& dir : offlineLoanDirectories(loanAccountDirectory(cfg.loanCacheDir, account))) {
        auto saved = loadOfflineLoan(dir, key.bytes);
        if (!saved || str(saved->metadata, "account") != account) continue;
        const auto id = str(saved->metadata, "loanId");
        if (id.empty() || offlineLoanDir(id) != dir) continue;
        json entry = obj(saved->metadata, "book");
        entry["loanId"] = id;
        entry["format"] = "ebook";
        if (str(entry, "title").empty()) entry["title"] = str(saved->metadata, "title");
        if (!entry.contains("dueDate")) entry["dueDate"] = num(saved->metadata, "until", 0);
        entry["renewable"] = false;
        entry["saved"] = true;
        entry["offlineOnly"] = true;
        out.push_back(std::move(entry));
    }
    return out;
}

void ClientImpl::markSavedLoans(json& loans) {
    if (!offlineReadingEnabled()) return;
    for (auto& item : loans) {
        if (str(item, "format") == "ebook" && hasOfflineCache(offlineLoanDir(str(item, "loanId"))))
            item["saved"] = true;
    }
}

void ClientImpl::reconcileOfflineLoans(json& checked) {
    if (!offlineReadingEnabled()) return;
    migrateOfflineLoan();
    const auto dirs = offlineLoanDirectories(loanAccountDirectory(cfg.loanCacheDir, str(session, "id")));
    if (dirs.empty()) return;
    const auto activeDirs = [&](const json& rows, std::set<std::string>& active) {
        std::set<std::string> ids;
        for (const auto& item : rows) {
            const auto id = str(item, "loanId");
            const auto due = num(item, "dueDate", 0);
            if (id.empty() || due <= 0 || !ids.insert(id).second) return false;
            if (due > now()) active.insert(offlineLoanDir(id));
        }
        return true;
    };
    std::set<std::string> active;
    if (!activeDirs(checked, active) ||
        std::all_of(dirs.begin(), dirs.end(), [&](const auto& dir) { return active.count(dir); })) return;

    // A cached GET can lag a renewal or a new loan. Confirm with the library
    // before deleting any encrypted copy that appears to have expired.
    authCache.clear();
    json raw;
    if (!patronList("loans", raw).ok) return;
    json fresh = json::array();
    for (const auto& item : raw) fresh.push_back(loan(item));
    active.clear();
    if (!activeDirs(fresh, active)) return;
    for (const auto& dir : dirs)
        if (!active.count(dir)) clearOfflineCache(dir);
    checked = std::move(fresh);
}

std::string ClientImpl::offlineKeyDirectory(const std::string& account) const {
    if (const auto* dir = std::getenv("BIBLO_LOAN_KEY_DIR")) return loanAccountDirectory(dir, account);
    return cfg.stateDir.empty() ? "" : loanAccountDirectory(cfg.stateDir + "/loan-keys", account);
}


Result ClientImpl::beginReader(std::unique_ptr<LoanReader> opened, json grant, int64_t started, bool online) {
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
                            {"title", str(readerGrant, "title")}, {"packagePath", reader->packagePath()}});
}

Result ClientImpl::authorizeLoan(const json& args, bool fresh, json& selected,
                                 std::string& readerKey, std::string& token) {
    if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
    const auto loanId = strArg(args, "loanId");
    if (loanId.empty()) return Result::fail("not_found", "No loan selected");
    if (mockAccount()) return Result::fail("offline", "Loan downloads require a live library account");
    // BIBLO_WDB_API_KEY in the environment is authoritative when set (an empty
    // value deliberately disables the built-in key). Otherwise a wdb-api-key
    // file in the state directory wins, and failing that the app key compiled
    // in from lib/WDB_API_KEY makes reading work out of the box.
    if (const auto* key = std::getenv("BIBLO_WDB_API_KEY")) {
        readerKey = key;
    } else {
        if (!cfg.stateDir.empty()) readerKey = readFile(cfg.stateDir + "/wdb-api-key");
        if (readerKey.empty()) readerKey = BIBLO_DEFAULT_WDB_API_KEY;
    }
    readerKey.erase(readerKey.find_last_not_of(" \t\r\n") + 1);
    if (readerKey.empty())
        return Result::fail("reader_setup", "The Biblo reader connection isn't configured");
    if (fresh) authCache.clear();
    json response;
    Result current = get(agencyPath("account/loans"), {}, response, true);
    if (!current.ok) return current;
    if (!response.is_object() || !response.contains("data") || !response["data"].is_array())
        return Result::fail("reader_recheck", "Couldn't confirm the loan status");
    const auto& list = response["data"];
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
    if (!selected.is_object() || selected["dueDate"].get<int64_t>() <= now())
        return Result::fail("not_found", "This loan has ended or is no longer on your account");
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
    token = str(auth.value("data", json::object()), "wdbToken");
    if (token.empty())
        return Result::fail("reader_auth", "Biblo didn't authorize access to its reader");
    return Result::success(nullptr);
}

namespace {

Result fetchLoan(const HttpOptions& http, const std::string& token, const std::string& readerKey,
                 const json& selected, const std::string& account, const std::string& cacheDir,
                 std::unique_ptr<LoanReader>& opened, OfflineLoan* retained, const Progress& progress) {
    Result result;
    try {
        pruneLoanCache(cacheDir, now());
        result = downloadLoanEpub(http, token, readerKey, selected, cacheDir, opened, retained, progress);
    } catch (const std::exception&) {
        return Result::fail("reader_download", "The Biblo reader returned an unexpected response");
    }
    if (!result.ok) return result;
    const auto until = std::min(selected["dueDate"].get<int64_t>(), result.data.value("checkoutEnd", int64_t(0)));
    const auto started = now();
    if (until <= started) return Result::fail("reader_expired", "This reading session has ended");
    return Result::success({{"until", until}, {"checkedAt", started}, {"account", account},
                            {"loanId", str(selected, "loanId")}, {"title", selected.value("title", "")},
                            {"book", selected}});
}

using LoanMainCall = std::function<Result(const std::function<Result(ClientImpl&)>&)>;

Result saveDownloadedLoan(const LoanMainCall& onMain, const json& args, const Progress& progress) {
    HttpOptions http;
    json selected;
    std::string account, token, readerKey, cacheRoot;
    OfflineKey key;
    const auto prepared = onMain([&](ClientImpl& c) {
        return c.asAccount(strArg(args, "account"), [&] {
            if (!c.offlineReadingEnabled())
                return Result::fail("reader_setup", "Offline reading is unavailable");
            account = str(c.session, "id");
            http = c.http;
            cacheRoot = c.cfg.loanCacheDir;
            auto grant = c.authorizeLoan(args, true, selected, readerKey, token);
            if (!grant.ok) return grant;
            key.bytes = offlineAccountKey(c.offlineKeyDirectory(account), true);
            if (key.bytes.empty())
                return Result::fail("reader_offline_save", "Couldn't store the offline key");
            return grant;
        });
    });
    if (!prepared.ok) return prepared;

    // No client or Lua state is used here. The saved loan will have its own
    // encrypted copy, so this transfer needs no shared streaming scratch file.
    std::unique_ptr<LoanReader> opened;
    auto fetched = fetchLoan(http, token, readerKey, selected, account, "", opened, nullptr, progress);
    if (!fetched.ok) return fetched;
    OfflineCacheStage stage(cacheRoot);
    if (!opened->saveOffline(stage.directory(), key.bytes, fetched.data))
        return Result::fail("reader_offline_save", "Couldn't save the offline download");
    opened.reset();

    return onMain([&](ClientImpl& c) {
        return c.asAccount(account, [&] {
            if (!c.offlineReadingEnabled())
                return Result::fail("reader_setup", "Offline reading is unavailable");
            if (fetched.data.value("until", int64_t{0}) <= now())
                return Result::fail("reader_expired", "This reading session has ended");
            OfflineKey current{offlineAccountKey(c.offlineKeyDirectory(account), false)};
            if (current.bytes.size() != key.bytes.size() ||
                CRYPTO_memcmp(current.bytes.data(), key.bytes.data(), key.bytes.size()) != 0)
                return Result::fail("reader_offline_save", "Couldn't save the offline download");
            if (!stage.publish(c.offlineLoanDir(str(selected, "loanId"))))
                return Result::fail("reader_offline_save", "Couldn't save the offline download");
            c.authCache.clear();
            return Result::success({{"saved", true}});
        });
    });
}

} // namespace

Result ClientImpl::openLiveLoan(const json& args, OfflineLoan* retained, const std::string* offlineKey) {
    if (signedIn() && !mockAccount() && !strArg(args, "loanId").empty()) reader.reset();
    json selected;
    std::string readerKey, token;
    auto result = authorizeLoan(args, retained != nullptr, selected, readerKey, token);
    if (!result.ok) {
        if (retained && result.code == "not_found" && result.status == 0)
            clearOfflineCache(offlineLoanDir(strArg(args, "loanId")));
        return result;
    }
    std::unique_ptr<LoanReader> opened;
    result = fetchLoan(http, token, readerKey, selected, str(session, "id"), cfg.loanCacheDir,
                       opened, retained, progress);
    if (!result.ok) return result;
    if (offlineKey) {
        if (!opened->saveOffline(offlineLoanDir(str(selected, "loanId")), *offlineKey, result.data))
            return Result::fail("reader_offline_save", "Couldn't save the offline download");
        authCache.clear();
    }
    const auto started = result.data.value("checkedAt", int64_t{0});
    return beginReader(std::move(opened), std::move(result.data), started, !offlineKey);
}

#endif

Result ClientAccess::downloadLoan(const MainCall& main, const json& args, const Progress& progress) {
#ifdef BIBLO_LOAN_READER
    return saveDownloadedLoan([&](const auto& phase) {
        return main([&](Client& client) {
            client.impl_->syncSession();
            return phase(*client.impl_);
        });
    }, args, progress);
#else
    (void)main;
    (void)args;
    (void)progress;
    return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
}

void ClientImpl::closeReader() {
#ifdef BIBLO_LOAN_READER
    reader.reset();
#endif
}

void ClientImpl::discardAccountLoans(const std::string& id) {
#ifdef BIBLO_LOAN_READER
    if (id == readerAccount) closeReader();
    clearLoanCache(cfg.loanCacheDir);
    const auto dir = loanAccountDirectory(cfg.loanCacheDir, id);
    for (const auto& loanDir : offlineLoanDirectories(dir)) clearOfflineCache(loanDir);
    clearOfflineCache(dir);
    clearOfflineKey(offlineKeyDirectory(id));
#else
    (void)id;
#endif
}

void ClientImpl::registerReaderOps() {
#ifdef BIBLO_LOAN_READER
    pruneLoanCache(cfg.loanCacheDir, now());
#endif
    define("read_loan", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        return openLiveLoan(args);
#else
        if (!signedIn()) return Result::fail("unauthorized", "Sign in first");
        if (mockAccount()) return Result::fail("offline", "Loan downloads require a live library account");
        (void)args;
        return Result::fail("reader_setup", "This build doesn't include the Biblo loan reader");
#endif
    });

    define("download_loan", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        return saveDownloadedLoan([this](const auto& phase) { return phase(*this); }, args, progress);
#else
        (void)args;
        return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
    });

    define("delete_offline_loan", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        if (!offlineReadingEnabled()) return Result::fail("reader_setup", "Offline reading is unavailable");
        migrateOfflineLoan();
        const auto id = strArg(args, "loanId");
        if (id.empty()) return Result::fail("not_found", "No loan selected");
        if (!clearOfflineCache(offlineLoanDir(id)))
            return Result::fail("reader_offline_save", "Couldn't remove the offline download");
        if (readerAccount == str(session, "id") && str(readerGrant, "loanId") == id) closeReader();
        authCache.clear();
        return Result::success(nullptr);
#else
        (void)args;
        return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
    });

    define("offline_loan_available", [this](const json&) {
#ifdef BIBLO_LOAN_READER
        const auto account = str(session, "id");
        if (!offlineReadingEnabled()) return Result::success({{"available", false}});
        migrateOfflineLoan();
        return Result::success({{"available", !offlineLoanDirectories(
            loanAccountDirectory(cfg.loanCacheDir, account)).empty()}});
#else
        return Result::success({{"available", false}});
#endif
    });

    define("save_offline_loan", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        if (!offlineReadingEnabled() || !readerActive(args))
            return Result::fail("reader_expired", "This reading session has ended");
        OfflineKey key{offlineAccountKey(offlineKeyDirectory(readerAccount), true)};
        if (key.bytes.empty()) return Result::fail("reader_offline_save", "Couldn't store the offline key");
        const auto dir = offlineLoanDirectory(loanAccountDirectory(cfg.loanCacheDir, readerAccount),
                                              str(readerGrant, "loanId"));
        if (!reader->saveOffline(dir, key.bytes, readerGrant))
            return Result::fail("reader_offline_save", "Couldn't save the offline download");
        authCache.clear();
        return Result::success(nullptr);
#else
        (void)args;
        return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
    });

    define("open_offline_loan", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        if (!offlineReadingEnabled()) return Result::fail("reader_setup", "Offline reading is unavailable");
        const auto account = str(session, "id");
        migrateOfflineLoan();
        const auto requested = strArg(args, "loanId");
        auto dir = offlineLoanDir(requested);
        if (requested.empty()) {
            const auto saved = offlineLoanDirectories(loanAccountDirectory(cfg.loanCacheDir, account));
            if (saved.size() == 1) dir = saved.front();
        }
        if (!hasOfflineCache(dir)) return Result::fail("not_found", "No saved copy of this loan");
        OfflineKey key{offlineAccountKey(offlineKeyDirectory(account), false)};
        auto saved = key.bytes.empty() ? nullptr : loadOfflineLoan(dir, key.bytes);
        if (!saved) return Result::fail("reader_offline_key", "Couldn't unlock the offline download. Save it again while online.");
        const auto owner = str(saved->metadata, "account");
        const auto id = str(saved->metadata, "loanId");
        if (owner != account || id.empty() || offlineLoanDir(id) != dir)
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
    });

    define("loan_reader_status", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        if (readerActive(args)) return Result::success(nullptr);
#else
        (void)args;
#endif
        return Result::fail("reader_expired", "This reading session has ended");
    });
    define("loan_reader_section", [this](const json& args) {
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
    });
    define("close_loan_reader", [this](const json& args) {
#ifdef BIBLO_LOAN_READER
        if (strArg(args, "reader") == readerId) reader.reset();
#else
        (void)args;
#endif
        return Result::success(nullptr);
    });
}

} // namespace biblo::detail
