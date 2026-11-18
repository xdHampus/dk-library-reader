#include "core.h"

#include <ereol/ApiEnv.h>
#include <ereol/Auth.h>
#include <ereol/Item.h>
#include <ereol/Profile.h>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <sys/stat.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

static const char* SHARED_URL =
    "https://firebasestorage.googleapis.com/v0/b/ereolen-app/o/production%2Fshared.json?alt=media";

static std::mutex apiMutex;  // the wrapper is not documented as thread-safe

Core::Core(std::string dataDir) : dataDir_(std::move(dataDir)) {
    fs::create_directories(dataDir_ + "/covers");
    fs::create_directories(dataDir_ + "/tickets");
    std::lock_guard<std::mutex> l(apiMutex);
    ereol::ApiEnv::syncAppVersion();  // required, or every authenticated call is rejected
}

// ---------------------------------------------------------------- session

static ereol::Token toToken(int64_t t, const std::string& s, const std::string& e, int lib) {
    ereol::Token tk;
    tk.timeFetched = t;
    tk.sessid = s;
    tk.expirationDate = e;
    tk.library = static_cast<ereol::Library>(lib);
    return tk;
}

void Core::saveSession() {
    std::string path = dataDir_ + "/session.json";
    json j = {{"timeFetched", tok_.timeFetched}, {"sessid", tok_.sessid},
              {"expirationDate", tok_.expirationDate}, {"library", tok_.library},
              {"libraryCode", libraryCode_},
              // Only the last four digits are kept, for the Account screen.
              {"cardTail", card_.size() > 4 ? card_.substr(card_.size() - 4) : card_}};
    {
        std::ofstream f(path, std::ios::trunc);
        f << j.dump();
    }
    chmod(path.c_str(), 0600);
}

bool Core::restoreSession() {
    std::ifstream f(dataDir_ + "/session.json");
    if (!f) return false;
    json j = json::parse(f, nullptr, false);
    if (j.is_discarded()) return false;
    tok_.timeFetched = j.value("timeFetched", int64_t(0));
    tok_.sessid = j.value("sessid", "");
    tok_.expirationDate = j.value("expirationDate", "");
    tok_.library = j.value("library", 0);
    libraryCode_ = j.value("libraryCode", "");
    card_ = j.value("cardTail", "");
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    std::lock_guard<std::mutex> l(apiMutex);
    auto r = ereol::Auth::isAuthenticated(tk);
    loggedIn_ = r.success() && r.data().value_or(false);
    return loggedIn_;
}

bool Core::login(const std::string& card, const std::string& pin,
                 const std::string& libraryCode, std::string& err) {
    auto lib = ereol::ApiEnv::getLibraryFromCode(libraryCode);
    if (!lib) { err = "Unknown library"; return false; }
    std::lock_guard<std::mutex> l(apiMutex);
    auto r = ereol::Auth::authenticate(card, pin, *lib);
    if (!r.success() || !r.data()) {
        err = r.code() == 11101 ? "Wrong card number or PIN" : ("Sign-in failed: " + r.message());
        return false;
    }
    auto tk = *r.data();
    tok_ = {tk.timeFetched, tk.sessid, tk.expirationDate, static_cast<int>(tk.library)};
    card_ = card;
    libraryCode_ = libraryCode;
    loggedIn_ = true;
    saveSession();
    return true;
}

void Core::logout() {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    {
        std::lock_guard<std::mutex> l(apiMutex);
        ereol::Auth::deauthenticate(tk);
    }
    fs::remove(dataDir_ + "/session.json");
    loggedIn_ = false;
}

// ---------------------------------------------------------------- records

// eReolen identifiers are base64 JSON: {"i":"<isbn>","s":"870970-basis:52237777","c":"ereolen"}.
// CQL's rec.id wants the "s" part.
static std::string recId(const std::string& id) {
    static const std::string tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, bits = -8;
    for (unsigned char c : id) {
        auto p = tbl.find(c);
        if (p == std::string::npos) break;
        val = (val << 6) + (int)p;
        bits += 6;
        if (bits >= 0) { out.push_back(char((val >> bits) & 0xFF)); bits -= 8; }
    }
    json j = json::parse(out, nullptr, false);
    if (j.is_object() && j.contains("s") && j["s"].is_string()) return j["s"];
    return id;  // already a record id
}

static std::string firstCreator(const ereol::Record& r) {
    if (r.creators && !r.creators->empty()) return (*r.creators)[0];
    if (r.contributors && !r.contributors->empty()) return (*r.contributors)[0].composedName;
    return "";
}

static Book fromRecord(const ereol::Record& r) {
    Book b;
    b.id = r.loanIdentifier.identifier;
    b.title = r.title;
    b.author = firstCreator(r);
    b.year = r.year.value_or("");
    b.publisher = r.publisher;
    // `description` is often a format note ("Downloades i EPUB-format"); the blurb is `abstract`.
    b.description = r.abstract.value_or("");
    if (b.description.empty() && r.description.find("EPUB") == std::string::npos) b.description = r.description;
    b.recordType = r.recordType.value_or("");
    b.format = r.format.value_or("");
    b.coverUrl = r.cover ? *r.cover : r.thumbnail.value_or("");
    if (r.subjects) b.subjects = *r.subjects;
    return b;
}

std::vector<Book> Core::loans(std::string& err) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    std::lock_guard<std::mutex> l(apiMutex);
    auto r = ereol::Profile::getLoans(tk);
    // With no loans the server sometimes answers "No result" instead of [].
    if (!r.success() && r.message().find("No result") != std::string::npos) return {};
    if (!r.success() || !r.data()) { err = "Could not load loans: " + r.message(); return {}; }
    const std::vector<ereol::LoanActive> loanList = *r.data();  // data() returns a copy
    std::vector<std::string> ids;
    for (auto& loan : loanList) ids.push_back(loan.loanIdentifier.identifier);
    std::map<std::string, ereol::Record> recs;
    if (!ids.empty()) {
        auto rr = ereol::Item::getRecords(ids, tk);
        if (rr.success() && rr.data()) recs = *rr.data();
    }
    std::vector<Book> out;
    for (auto& loan : loanList) {
        Book b;
        auto it = recs.find(loan.loanIdentifier.identifier);
        if (it != recs.end()) b = fromRecord(it->second);
        b.id = loan.loanIdentifier.identifier;
        if (b.title.empty()) b.title = loan.loanIdentifier.isbn;
        b.expires = loan.expireDate;
        out.push_back(b);
    }
    std::sort(out.begin(), out.end(), [](const Book& a, const Book& b) { return a.expires < b.expires; });
    // Audiobooks are out of scope for v1 (D11), but an existing audio loan is
    // still the user's loan: it is listed, just never offered for download.
    return out;
}

std::vector<Book> Core::search(const std::string& query, int offset, int& total, std::string& err) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    ereol::QuerySettings s;
    s.startIndex = offset;
    s.endIndex = 20;  // a count, not an end offset (verified live 2026-07-25)
    std::lock_guard<std::mutex> l(apiMutex);
    auto r = ereol::Item::search(query, tk, s);
    if (!r.success() || !r.data()) { err = "Search failed: " + r.message(); return {}; }
    const ereol::PageResult page = *r.data();
    total = page.count;
    std::vector<Book> out;
    for (auto& collection : page.data) {
        // One entry per title; prefer the ebook edition, hide audio-only titles (D11).
        const ereol::Record* pick = nullptr;
        for (auto& rec : collection)
            if (rec.recordType.value_or("") == "ebook") { pick = &rec; break; }
        if (pick) out.push_back(fromRecord(*pick));
    }
    std::vector<std::string> missing;
    for (auto& b : out) if (b.coverUrl.empty()) missing.push_back(b.id);
    if (!missing.empty()) {
        auto c = ereol::Item::getCoverUrls(missing, tk);
        if (c.success() && c.data()) {
            const auto urls = *c.data();
            for (auto& b : out) if (b.coverUrl.empty() && urls.count(b.id)) b.coverUrl = urls.at(b.id);
        }
    }
    return out;
}

std::optional<Book> Core::product(const std::string& id, std::string& err) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    std::lock_guard<std::mutex> l(apiMutex);
    auto rr = ereol::Item::getRecords({id}, tk);
    if (!rr.success() || !rr.data() || rr.data()->empty()) { err = "Could not load title: " + rr.message(); return std::nullopt; }
    const auto recMap = *rr.data();
    Book b = fromRecord(recMap.begin()->second);
    b.id = id;
    if (b.coverUrl.empty()) {
        auto c = ereol::Item::getCoverUrls({id}, tk);
        if (c.success() && c.data()) { const auto m = *c.data(); if (m.count(id)) b.coverUrl = m.at(id); }
    }
    {
        // Blue books are the facet.extratitles shelf of shared.json's "Bøger, du altid kan låne".
        ereol::QuerySettings qs; qs.startIndex = 0; qs.endIndex = 1;
        auto q = ereol::Item::search("rec.id=" + recId(id) + " AND facet.extratitles=\"ekstra titler\"", tk, qs);
        b.blue = q.success() && q.data() && q.data()->count > 0;
    }
    if (loggedIn_) {
        auto st = ereol::Item::getLoanStatuses({id}, tk);
        if (st.success() && st.data()) { const auto m = *st.data(); if (m.count(id)) b.loanStatus = m.at(id); }
        auto loans = ereol::Profile::getLoans(tk);
        if (loans.success() && loans.data()) {
            const auto list = *loans.data();
            for (auto& l2 : list)
                if (l2.loanIdentifier.identifier == id) b.expires = l2.expireDate;
        }
    }
    return b;
}

AccountInfo Core::account(std::string& err) {
    AccountInfo a;
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    auto lib = static_cast<ereol::Library>(tok_.library);
    a.libraryName = ereol::ApiEnv::getLibraryName(lib);
    a.cardMasked = "•••• " + (card_.size() > 4 ? card_.substr(card_.size() - 4) : card_);
    std::lock_guard<std::mutex> l(apiMutex);
    auto p = ereol::Profile::getLibraryProfile(lib);
    if (p.success() && p.data()) {
        a.maxLoans = p.data()->maxConcurrentLoansPerBorrower;
        a.maxReservations = p.data()->maxConcurrentReservationsPerBorrower;
    }
    auto loans = ereol::Profile::getLoans(tk);
    if (loans.success() && loans.data()) a.loans = static_cast<int>(loans.data()->size());
    else err = loans.message();
    auto res = ereol::Profile::getReservations(tk);
    if (res.success() && res.data()) a.reservations = static_cast<int>(res.data()->size());
    auto cl = ereol::Profile::getCheckList(tk);
    if (cl.success() && cl.data()) a.wantToRead = static_cast<int>(cl.data()->size());
    return a;
}

bool Core::isBlue(const std::string& id) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    ereol::QuerySettings qs; qs.startIndex = 0; qs.endIndex = 1;
    std::lock_guard<std::mutex> l(apiMutex);
    auto q = ereol::Item::search("rec.id=" + recId(id) + " AND facet.extratitles=\"ekstra titler\"", tk, qs);
    return q.success() && q.data() && q.data()->count > 0;
}

std::vector<Book> Core::blueEbooks(const std::string& query, std::string& err) {
    int total = 0;
    std::string q = "facet.extratitles=\"ekstra titler\"";
    if (!query.empty()) q = "(" + query + ") AND " + q;
    auto out = search(q, 0, total, err);
    for (auto& b : out) b.blue = true;
    return out;
}

bool Core::borrow(const std::string& id, std::string& err) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    std::lock_guard<std::mutex> l(apiMutex);
    auto r = ereol::Item::createLoan(id, tk);
    if (!r.success()) {
        // 11251: eReolen refuses loans for this card right now ("Kan ikke oprette
        // lånet - prøv igen senere"). The wrapper's own message is generic.
        err = r.code() == 11251 ? "eReolen won't lend to this card right now. Try again later, or check the card on ereolen.dk."
                                : "Could not borrow: " + r.message();
        return false;
    }
    return true;
}

std::string Core::downloadTicket(const std::string& id, std::string& err) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    std::lock_guard<std::mutex> l(apiMutex);
    auto loans = ereol::Profile::getLoans(tk);
    if (!loans.success() || !loans.data()) { err = loans.message(); return ""; }
    const auto list = *loans.data();
    for (auto& loan : list) {
        if (loan.loanIdentifier.identifier != id) continue;
        std::string name = id;
        std::replace(name.begin(), name.end(), ':', '_');
        auto r = ereol::Item::download(dataDir_ + "/tickets", name, loan);
        if (!r.success() || !r.data()) { err = r.message(); return ""; }
        return *r.data();
    }
    err = "Not an active loan";
    return "";
}

// ---------------------------------------------------------------- front page

static std::string titleKey(std::string t) {
    // "Tvunget til tavshed (Ved Susanne Storm)" and "X : subtitle" collapse to one key.
    auto p = t.find('(');
    if (p != std::string::npos) t = t.substr(0, p);
    p = t.find(" :");
    if (p != std::string::npos) t = t.substr(0, p);
    while (!t.empty() && isspace((unsigned char)t.back())) t.pop_back();
    std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return std::tolower(c); });
    return t;
}

std::vector<Shelf> Core::frontPage(std::string& err) {
    std::string path = dataDir_ + "/shared.json";
    bool stale = !fs::exists(path) ||
        (fs::file_time_type::clock::now() - fs::last_write_time(path)) > std::chrono::hours(24);
    if (stale && !fetchFile(SHARED_URL, path) && !fs::exists(path)) {
        err = "Could not load the front page";
        return {};
    }
    std::ifstream f(path);
    json raw = json::parse(f, nullptr, false);
    if (raw.is_discarded()) { err = "Front page data is unreadable"; return {}; }
    std::vector<Shelf> out;
    const json& fp = raw.value("front_page", json::object());
    json covers = fp.value("shelves_cover_urls", json::object());
    for (auto& shelf : fp.value("shelves", json::array())) {
        if (shelf.value("type", "") != "carousel" || shelf.value("title", "").empty()) continue;
        Shelf s;
        s.title = shelf.value("title", "");
        std::set<std::string> seen;
        for (auto& item : shelf.value("items", json::array())) {
            Book b;
            b.id = item.value("identifier", "");
            b.title = item.value("title", "");
            if (b.id.empty() || b.title.empty() || !seen.insert(titleKey(b.title)).second) continue;
            auto cr = item.value("creators", json::array());
            if (!cr.empty() && cr[0].is_string()) b.author = cr[0];
            if (covers.contains(b.id) && covers[b.id].is_string()) b.coverUrl = covers[b.id];
            s.items.push_back(b);
        }
        if (!s.items.empty()) out.push_back(s);
    }
    return out;
}

// ---------------------------------------------------------------- covers / http

static size_t writeFile(void* p, size_t sz, size_t n, void* f) { return fwrite(p, sz, n, (FILE*)f); }

bool Core::fetchFile(const std::string& url, const std::string& path) {
    std::string tmp = path + ".part";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    CURL* c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeFile);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    std::string ca = ereol::ApiEnv::getCaBundle();
    if (!ca.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, ca.c_str());
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    fclose(f);
    if (rc != CURLE_OK) { fs::remove(tmp); return false; }
    fs::rename(tmp, path);  // atomic arrival
    return true;
}

std::string Core::coverPath(const Book& b) {
    if (b.coverUrl.empty()) return "";
    std::string name = b.id;
    std::replace(name.begin(), name.end(), ':', '_');
    std::replace(name.begin(), name.end(), '/', '_');
    std::string path = dataDir_ + "/covers/" + name;
    if (fs::exists(path)) return path;
    return fetchFile(b.coverUrl, path) ? path : "";
}

std::string formatDate(int64_t t) {
    if (t <= 0) return "unknown";
    time_t tt = static_cast<time_t>(t);
    char buf[32];
    strftime(buf, sizeof buf, "%-d %b %Y", localtime(&tt));
    return buf;
}

int daysLeft(int64_t t) {
    return static_cast<int>((t - static_cast<int64_t>(time(nullptr))) / 86400);
}

std::string libraryDisplayName(const std::string& code) {
    auto lib = ereol::ApiEnv::getLibraryFromCode(code);
    return lib ? ereol::ApiEnv::getLibraryName(*lib) : code;
}

std::map<std::string, std::string> Core::loanStatuses(const std::vector<std::string>& ids) {
    ereol::Token tk = toToken(tok_.timeFetched, tok_.sessid, tok_.expirationDate, tok_.library);
    std::lock_guard<std::mutex> l(apiMutex);
    auto st = ereol::Item::getLoanStatuses(ids, tk);
    if (!st.success() || !st.data()) return {};
    return *st.data();
}
