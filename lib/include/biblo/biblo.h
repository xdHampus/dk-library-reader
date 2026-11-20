// libbiblo: a client for the API behind Biblo, the Danish public libraries'
// e-book and audiobook app (api.detdigitalefolkebibliotek.dk).
//
// Every operation is Client::call(name, args) and returns a Result whose
// `data` is a *normalized* JSON document: the shapes below, not the raw API.
// The front ends read only these shapes, so an API change is absorbed in one
// place (src/normalize.cpp). Each operation's arguments, result and error
// codes are listed in docs/operations.md (generated from src/operations.cpp
// and the shapes block below by `biblo-cli --markdown`).
//
// BEGIN SHAPES
// A trailing ? marks a field that may be absent. Dates are unix seconds
// (0 when the server sent none or an unreadable one). `format` is "ebook",
// "audiobook", "podcast" or "other".
//
//   Work         Search and list results carry:
//                { id, title, creators: [string], creator, cover?, year?: string,
//                  publisher?, formats: [format], format, blue: bool,
//                  series?: { title, number? } }
//                `work` adds:
//                { description?, originalTitle?, extent?, language?, shelfmark?,
//                  audience?, subjects: [string], genre: [string],
//                  series?: { id, title, number? }, materialId?, isbn?,
//                  records: [ { recordId, format, title, blue, isbn?, year?, edition?,
//                               extent?, cover?, originalTitle?, publisher?, pages?,
//                               language?, contributors?: [string], audience?,
//                               notes?: [string], shelfmark?, source?, onlineUrl? } ],
//                  related: [ { type, title, url } ],
//                  availability: [ { format, available, reservable, blue, online } ],
//                  external?: true, online?: { url, source }, favorite?: true,
//                  loan?: Loan, reservation?: Reservation }
//                `blue`: always available, outside the loan quota.
//                `online`: the e-book is offered only on the web (eReolen Global,
//                read in OverDrive's Libby): Biblo neither lends it nor has a sample.
//   SearchPage   { total, offset, items: [Work] }
//   Page         { title, subtitle, shelves: [Shelf] }
//   Shelf        { id, title, items: [Work] }
//   Loan         { loanId, materialId, workId, title, creator, cover?, year?, isbn?,
//                  format, blue, loanDate, dueDate, renewable, account? }
//   Reservation  { reservationId, materialId, workId, title, creator, cover?, format,
//                  status: "ready" | "waiting", blue, reservationDate,
//                  claimId?, readyUntil?, queuePosition?, expectedDate?, account? }
//                "ready": borrow it with convert_reservation before readyUntil.
//   Account      { id, name, card, agencyId, agencyName?, loans: number,
//                  reservations: number, favorites?: number,
//                  quotas: [ { kind: "ebook" | "audiobook", used, max } ],
//                  reservationMax, loanDays, blueUsed, blueMax,
//                  email?: { address, notify }, phone?: { number, notify },
//                  feesOutstanding (DKK), unreadMessages, pinLength? }
//   Agency       { id, name, city? }
//   Download     { kind: "sample", id (work), format, title, creator, path,
//                  size (bytes), savedAt }: a file saved on this device.
//   account tag  { id, name }: whose a Loan or Reservation is, on multi-account lists.
//   card         always masked for display ("010190-••••"); the full number is
//                never stored.
// END SHAPES
//
// Mock mode answers from JSON fixtures instead of the network:
//   mock = "all"      every request, fully offline (screenshots, tests)
//   mock = "account"  only what needs a signed-in user; browsing stays live
//   mock = ""         nothing (default)
//
// Threading and ownership: a Client is not thread-safe and not reentrant.
// Use one per thread (or serialise calls); every call blocks until the
// network answers (30 s timeout per request). Several Clients, also in
// different processes, may share a stateDir: accounts.json is re-read when
// another process changed it and written under an flock(2) lock. Other
// state files (demo patrons, recent searches) are last-writer-wins.
//
// Borrowing is real; reading a loan is not part of this library.
#pragma once

#include <nlohmann/json.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace biblo {

using json = nlohmann::json;

namespace detail {
struct ClientAccess;
struct ClientImpl;
}  // namespace detail

// The library version, e.g. "0.3.0" (lib/VERSION).
const char* version();

struct Config {
    std::string baseUrl = "https://api.detdigitalefolkebibliotek.dk/";
    std::string caBundle;    // empty: the TLS backend's default trust store
    std::string userAgent;   // empty: "dk-library-reader/<version>"
    std::string mock;        // "", "account" or "all"
    std::string mockDir;     // fixture directory (installed under share/biblo/mock)
    std::string stateDir;    // session, tokens, demo state, samples; "" = memory only
    std::string agencyId;    // the library; may also come from the session
    std::string loanCacheDir; // optional encrypted archive and offline-loan cache
    bool record = false;     // save live catalogue responses into mockDir/api (biblo-cli --record)
};

struct Result {
    bool ok = false;
    long status = 0;         // HTTP status; 0 if the request never completed
    std::string error;       // human-readable, English
    std::string code;        // machine-readable, see docs/operations.md; "partial" may accompany ok
    json data;               // normalized document, see above

    static Result fail(std::string code, std::string error, long status = 0) {
        Result r;
        r.code = std::move(code);
        r.error = std::move(error);
        r.status = status;
        return r;
    }
    static Result success(json data, long status = 200) {
        Result r;
        r.ok = true;
        r.status = status;
        r.data = std::move(data);
        return r;
    }
};

// One operation's contract, as documented in docs/operations.md.
struct OperationInfo {
    std::string name;
    std::string group;                 // "session", "catalogue", "patron", "other"
    std::string summary;
    std::string args;                  // "query: string; offset?: int = 0", or "none"
    std::string result;                // a shape name from above, or an inline shape
    std::vector<std::string> errors;   // codes specific to it (besides network, server, offline, internal)
};
const std::vector<OperationInfo>& operationInfo();

struct ErrorCodeInfo {
    std::string code, meaning;
};
const std::vector<ErrorCodeInfo>& errorCodes();  // every Result::code there is

class Client {
public:
    explicit Client(Config cfg);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Generic entry point used by the Lua module. `name` is one of
    // operations(); `args` is an object of named arguments. Never throws.
    Result call(const std::string& name, const json& args);
    std::vector<std::string> operations() const;
    // Supplies one EPUB resource to an in-process, active protected reader.
    bool loanResource(const std::string& reader, const std::string& path,
                      std::string& bytes, std::string& mediaType);

    // Rebuilds an active loan's EPUB for an in-process renderer. The caller
    // must keep these bytes in memory and release them when the reader closes.
    bool loanEpub(const std::string& reader, std::string& bytes);
    // flowFixedLayout adapts fixed-layout books for older in-process renderers.
    bool loanEpub(const std::string& reader, std::string& bytes, bool flowFixedLayout);

    // Typed conveniences for C++ callers; each is call() underneath.
    Result agencies() { return call("agencies", json::object()); }
    Result frontPage() { return call("front_page", json::object()); }
    Result search(const std::string& query, int offset = 0, int limit = 20) {
        return call("search", {{"query", query}, {"offset", offset}, {"limit", limit}});
    }
    Result work(const std::string& id) { return call("work", {{"id", id}}); }
    Result account() { return call("account", json::object()); }
    Result loans() { return call("loans", json::object()); }
    Result reservations() { return call("reservations", json::object()); }
    Result borrow(const std::string& workId) { return call("borrow", {{"id", workId}}); }

    bool signedIn() const;

    // Called while call() downloads a file (`sample`), on the calling thread,
    // with bytes done and the total (-1 while unknown). Return false to cancel;
    // the call then fails with code "cancelled". Don't call() from inside it.
    using Progress = std::function<bool(int64_t done, int64_t total)>;
    void setProgress(Progress fn);

private:
    friend struct detail::ClientAccess;  // test hooks (src/client_access.h)
    std::unique_ptr<detail::ClientImpl> impl_;
};

}  // namespace biblo
