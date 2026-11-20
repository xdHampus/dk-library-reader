// Internal: the state behind a Client and the pieces it is built from.
//
//   client.cpp     Client, construction, the operation registry
//   session.cpp    accounts on the device, tokens, the session operations
//   transport.cpp  one API exchange: mock snapshots, cache, network, errors
//   catalogue.cpp  anonymous operations (search, works, pages, samples)
//   patron.cpp     signed-in operations, written once against a Backend
//   live.cpp       Backend for the real patron API
//   demo.cpp       Backend for the demo patrons (mock = "account" | "all")
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "biblo/biblo.h"
#include "http.h"
#include "mock.h"
#ifdef BIBLO_LOAN_READER
#include "loan_reader.h"
#endif

namespace biblo::detail {

int64_t now();
std::string randomHex(size_t n);  // from the OS entropy source; thread-safe
int intArg(const json& args, const char* key, int dflt);
std::string strArg(const json& args, const char* key);
// "ebook" (default) or "audiobook": which edition borrow, reserve and sample act on.
std::string formatArg(const json& args);
// "/v1/agencies/746100/series/abc?x=1" -> path "v1/agencies/746100/series/abc", query x=1.
void splitUrl(const std::string& url, std::string& path, std::vector<std::pair<std::string, std::string>>& query);
// "0101901234" -> "010190-••••"
std::string maskCard(const std::string& card);
// Whether a LoanDto list has this work in the record's format (a title can
// be on loan as e-book and as audiobook at the same time).
bool hasLoan(const json& loans, const std::string& workId, const json& record);

constexpr int kBlueMax = 30;  // always-available titles at a time (Biblo's own rule)

// The "prefetch" operation (prefetch.cpp): background downloads to files.
Result prefetchFiles(const HttpOptions& http, const json& files);

struct ClientImpl;

// The patron operations' two implementations: the real API (LiveBackend)
// and the demo patrons (DemoBackend). Results are raw DTOs where the
// operation normalizes them, normalized shapes where it does not. Callers
// have checked signedIn() and run asAccount().
class Backend {
public:
    virtual ~Backend() = default;
    virtual bool canReturn() const = 0;
    virtual int loanDays() = 0;
    virtual Result login(const std::string& card, const std::string& pin, const std::string& agency) = 0;
    virtual void signOut() = 0;                                 // the active account, best effort
    virtual Result loans(json& dtos) = 0;                       // [LoanDto]
    virtual Result reservations(json& dtos) = 0;                // [ReservationItemDto]
    virtual Result account(json& acc, json& quotas) = 0;        // AccountDto, QuotaDto
    virtual Result favoriteIds(std::vector<std::string>& ids) = 0;
    virtual Result favorites(json& works) = 0;                  // [Work]
    virtual Result borrow(const json& args) = 0;                // Loan
    virtual Result giveBack(const std::string& loanId) = 0;     // {}
    virtual Result reserve(const json& args) = 0;               // Reservation
    virtual Result cancelReservation(const std::string& id) = 0;
    virtual Result setFavorite(const std::string& workId, bool on) = 0;
    virtual Result messages(json& dtos) = 0;                    // [MessageDto]
    virtual Result markSeen(const std::string& id) = 0;
    virtual Result deleteMessages(const std::vector<std::string>& ids) = 0;
    virtual Result fees(json& dtos) = 0;                        // [FeeDto]
    virtual Result renew(const std::vector<std::string>& loanIds) = 0;  // [Loan]
    virtual Result convertReservation(const std::string& reservationId, const std::string& claimId) = 0;
    virtual Result updateContact(const json& args) = 0;         // {}; the op then answers the Account
    virtual Result changePin(const std::string& oldPin, const std::string& newPin) = 0;
};

std::unique_ptr<Backend> makeLiveBackend(ClientImpl& c);
std::unique_ptr<Backend> makeDemoBackend(ClientImpl& c);

using Operation = std::function<Result(const json&)>;

struct ClientImpl {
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
    // Signed-in GETs, "<account id> <key>": a screen and the next one ask
    // for the same loans and reservations. Short, and cleared by any change.
    std::map<std::string, Cached> authCache;
    static constexpr int64_t kAuthFresh = 60;
    static constexpr size_t kCacheMax = 200;
    std::map<std::string, Operation> ops;
    Transport transport;            // the network; tests substitute a fake
    std::function<std::string(const std::string&, std::string&)> downloader;  // sample files, likewise
    Progress progress;              // Client::setProgress; read by downloader
    std::unique_ptr<Backend> backend;

#ifdef BIBLO_LOAN_READER
    std::unique_ptr<LoanReader> reader;
    std::string readerId, readerAccount;
    json readerGrant;
    int64_t readerUntil = 0;
    std::chrono::steady_clock::time_point readerDeadline;

    bool readerActive(const json& args);
    bool offlineReadingEnabled() const;
    std::string offlineLoanDir(const std::string& loanId) const;
    std::string migrateOfflineLoan();
    json savedLoans();
    void reconcileOfflineLoans(json& checked);
    void markSavedLoans(json& loans);
    std::string offlineKeyDirectory(const std::string& account) const;
    Result beginReader(std::unique_ptr<LoanReader> opened, json grant, int64_t started, bool online);
    Result authorizeLoan(const json& args, bool fresh, json& selected, std::string& readerKey, std::string& token);
    Result openLiveLoan(const json& args, OfflineLoan* retained = nullptr, const std::string* offlineKey = nullptr);
#endif
    Result patronLoans();
    void registerReaderOps();
    void closeReader();
    void discardAccountLoans(const std::string& id);

    explicit ClientImpl(Config c);

    bool mockAll() const { return cfg.mock == "all"; }
    bool mockAccount() const { return cfg.mock == "all" || cfg.mock == "account"; }

    // ---- operations (client.cpp)
    void define(const std::string& name, Operation fn);  // must be in operationInfo()
    Result run(const std::string& name, const json& args) { return ops.at(name)(args); }
    void registerSessionOps();
    void registerCatalogueOps();
    void registerPatronOps();

    // ---- session (session.cpp)
    std::string stateSecret(const std::string& name, size_t len);
    std::vector<json> visibleAccounts() const;
    json findAccount(const std::string& id) const;
    std::string cardHash(const std::string& agency, const std::string& card) const;
    json findCard(const std::string& agency, const std::string& card) const;
    void activate(const json& account);
    std::string storePath() const { return cfg.stateDir + "/accounts.json"; }
    void loadSession();
    void syncSession();
    void saveSession();
    void removeAccount(const std::string& id);
    bool signedIn() const;
    std::string agencyId() const;
    Result asAccount(const std::string& id, const std::function<Result()>& fn);
    json accountTag() const;
    Result forAccounts(const json& args, const std::function<Result()>& fn);
    Result refreshIfNeeded();
    Result refresh();
    void storeTokens(const json& tok);
    Result exchangeCode(const std::string& code, const std::string& agency, const std::string& card);
    json recentSearches();
    void rememberSearch(const std::string& q);

    // ---- transport (transport.cpp)
    Result toResult(const HttpResponse& r, json* raw);
    void appHeaders(HttpRequest& req);
    HttpResponse transmit(const HttpRequest& req);
    HttpResponse sendAuth(HttpRequest& req);
    Result api(HttpRequest req, json* raw, bool needsAuth = false);
    void remember(const std::string& key, const std::string& body);
    Result get(const std::string& path, std::vector<std::pair<std::string, std::string>> query, json& out,
               bool needsAuth = false);
    Result getUrl(const std::string& url, json& out);
    void prefetchUrls(const std::vector<std::string>& urls);
    void warm(const std::vector<std::string>& patron, const std::vector<std::string>& catalogue = {});
    std::vector<std::string> patronPaths() const;  // everything `account` reads
    // Content pages on disk (transport.cpp): shown at once, refreshed behind.
    std::string diskCopyPath(const HttpRequest& req, const std::string& key) const;
    bool diskCopy(const HttpRequest& req, const std::string& key, std::string& body);
    void pruneDiskCopies();
    std::string agencyPath(const std::string& rest) const { return "v1/agencies/" + agencyId() + "/" + rest; }
    static Result needAgency() { return Result::fail("no_library", "Choose your library first"); }

    // ---- catalogue (catalogue.cpp)
    json hydrateShelves(const json& elements, int max);
    Result page(const std::string& url, int max);
    Result knownPage(const char* which, int max);
    // Raw WorkDto plus the manifestation to act on: the e-book, or with
    // `want` = "audiobook" the audiobook. Without either, the first one.
    Result rawWork(const std::string& id, json& work, json& record, const std::string& want = "");
    std::string sampleDir() const;
    // Downloaded files: <sampleDir>/index.json, { "<file name>": Download }.
    json downloadIndex(const std::string& dir) const;
    bool saveDownloadIndex(const std::string& dir, const json& index) const;
    // Fetch `url` to `path`, reporting progress; with mock = "all", copy the
    // offline fixture instead. A Result with code "cancelled" if stopped.
    Result fetchFile(const std::string& url, const std::string& path, const std::string& fixture);

    // ---- patron (patron.cpp)
    Result patronList(const std::string& which, json& dtos);  // "loans" | "reservations"
};

}  // namespace biblo::detail
