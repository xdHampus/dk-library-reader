#include "impl.h"

#include <algorithm>
#include <cstdlib>

#include "normalize.h"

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
    const auto* online = std::getenv("BIBLO_WDB_APPROVED");
    const auto* offline = std::getenv("BIBLO_WDB_OFFLINE_APPROVED");
    return online && offline && std::string(online) == "1" && std::string(offline) == "1" &&
        !cfg.loanCacheDir.empty() && !offlineKeyDirectory(str(session, "id")).empty() && signedIn() && !mockAccount();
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
                            {"title", str(readerGrant, "title")}, {"packagePath", reader->packagePath()},
                            {"canSaveOffline", online && offlineReadingEnabled()}});
}

Result ClientImpl::openLiveLoan(const json& args, OfflineLoan* retained, const std::string* offlineKey) {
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

void ClientImpl::closeReader() {
#ifdef BIBLO_LOAN_READER
    reader.reset();
#endif
}

void ClientImpl::discardAccountLoans(const std::string& id) {
#ifdef BIBLO_LOAN_READER
    if (id == readerAccount) closeReader();
    clearLoanCache(cfg.loanCacheDir);
    clearOfflineCache(loanAccountDirectory(cfg.loanCacheDir, id));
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

    define("offline_loan_available", [this](const json&) {
#ifdef BIBLO_LOAN_READER
        const auto account = str(session, "id");
        return Result::success({{"available", offlineReadingEnabled() &&
            hasOfflineCache(loanAccountDirectory(cfg.loanCacheDir, account))}});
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
        if (reader->saveOffline(loanAccountDirectory(cfg.loanCacheDir, readerAccount), key.bytes, readerGrant))
            return Result::success(nullptr);
        return Result::fail("reader_offline_save", "Couldn't save the offline download");
#else
        (void)args;
        return Result::fail("reader_setup", "Offline reading is unavailable");
#endif
    });

    define("open_offline_loan", [this](const json& args) {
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
