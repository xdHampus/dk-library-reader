// libbiblo: a client for the API behind Biblo, the Danish public libraries'
// e-book and audiobook app (api.detdigitalefolkebibliotek.dk).
//
// Every operation returns a Result whose `data` is a *normalized* JSON
// document: the shapes below, not the raw API. Both front ends (the KOReader
// plugin through the Lua module, the Kindle app through C++) read only these
// shapes, so an API change is absorbed in one place (src/normalize.cpp).
//
//   Work        { id, title, subtitle, creators: [string], creator, year,
//                 publisher, language, description, cover, format,
//                 formats: [string], series: { id, title, number }?,
//                 materialId?, isbn?, availability? }
//               format is "ebook" | "audiobook" | "podcast" | "other".
//   Page        { total, offset, items: [Work] }
//   Shelf       { id, title, items: [Work] }
//   Loan        { loanId, materialId, workId, title, creator, cover, format,
//                 loanDate, dueDate, renewable }          (dates: unix seconds)
//   Reservation { reservationId, workId, title, creator, cover, format,
//                 status, queuePosition?, expiresDate? }
//   Account     { name, card, agencyId, agencyName, loans, reservations,
//                 quotas: [ { kind, used, max } ] }
//   Agency      { id, name, municipality? }
//
// Mock mode answers from JSON fixtures instead of the network:
//   mock = "all"      every request, fully offline (screenshots, tests)
//   mock = "account"  only what needs a signed-in user; browsing stays live
//   mock = ""         nothing (default)
#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace biblo {

using json = nlohmann::json;

const char* version();

struct Config {
    std::string baseUrl = "https://api.detdigitalefolkebibliotek.dk/";
    std::string caBundle;    // empty: the TLS backend's default trust store
    std::string userAgent = "biblo-ereader/0.2";
    std::string mock;        // "", "account" or "all"
    std::string mockDir;     // fixture directory (installed under share/biblo/mock)
    std::string stateDir;    // where the session and mock state are kept; "" = memory only
    std::string agencyId;    // the library; may also come from the session
    bool record = false;     // save live catalogue responses into mockDir/api (biblo-cli --record)
    std::string loanCacheDir; // optional; empty keeps protected loan archives in memory only
};

struct Result {
    bool ok = false;
    long status = 0;         // HTTP status; 0 if the request never completed
    std::string error;       // human-readable, English
    std::string code;        // machine-readable: "unauthorized", "network", "not_found", ...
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

class Client {
public:
    explicit Client(Config cfg);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Generic entry point used by the Lua module. `name` is one of
    // operations(); `args` is an object of named arguments.
    Result call(const std::string& name, const json& args);
    std::vector<std::string> operations() const;
    // Supplies one EPUB resource to an in-process, active protected reader.
    bool loanResource(const std::string& reader, const std::string& path,
                      std::string& bytes, std::string& mediaType);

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

private:
    struct Impl;
    Impl* impl_;
};

}  // namespace biblo
