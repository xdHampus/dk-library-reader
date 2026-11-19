#include "core.h"

#include <curl/curl.h>
#include <glib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <ctime>
#include <filesystem>

#include "biblo/biblo.h"
#include "i18n.h"

namespace fs = std::filesystem;
using biblo::json;

namespace {

std::string s(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}

int64_t n(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<int64_t>() : 0;
}

bool b(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_boolean() && it->get<bool>();
}

Book toBook(const json& w) {
    Book out;
    out.id = s(w, "id");
    if (out.id.empty()) out.id = s(w, "workId");
    out.title = s(w, "title");
    out.author = s(w, "creator");
    out.year = s(w, "year");
    out.publisher = s(w, "publisher");
    out.description = s(w, "description");
    out.format = s(w, "format");
    out.coverUrl = s(w, "cover");
    out.blue = b(w, "blue");
    out.favorite = b(w, "favorite");
    if (w.contains("series") && w["series"].is_object()) {
        out.series = s(w["series"], "title");
        std::string num = s(w["series"], "number");
        if (!num.empty()) out.series += ", " + num;
    }
    for (const auto& f : w.value("formats", json::array()))
        if (f.is_string()) out.formats.push_back(f);
    for (const auto& f : w.value("subjects", json::array()))
        if (f.is_string()) out.subjects.push_back(f);
    for (const auto& r : w.value("related", json::array()))
        out.related.push_back({s(r, "type"), s(r, "title"), s(r, "url")});
    // Availability of the ebook (the format this app borrows).
    for (const auto& a : w.value("availability", json::array())) {
        if (s(a, "format") != "ebook") continue;
        out.availability = b(a, "available") ? "available" : b(a, "reservable") ? "reservable" : "unavailable";
    }
    auto owner = [&](const json& item) {
        if (item.contains("account") && item["account"].is_object()) {
            out.ownerId = s(item["account"], "id");
            out.ownerName = s(item["account"], "name");
        }
    };
    owner(w);
    if (w.contains("loan")) {
        owner(w["loan"]);
        out.loanId = s(w["loan"], "loanId");
        out.loanFormat = s(w["loan"], "format");
        out.loanDate = n(w["loan"], "loanDate");
        out.expires = n(w["loan"], "dueDate");
    }
    if (w.contains("reservation")) {
        if (!w.contains("loan")) owner(w["reservation"]);
        out.reservationId = s(w["reservation"], "reservationId");
        out.expectedDate = n(w["reservation"], "expectedDate");
    }
    // Loan and reservation documents.
    if (!s(w, "loanId").empty()) {
        out.loanId = s(w, "loanId");
        out.loanFormat = s(w, "format");
        out.loanDate = n(w, "loanDate");
        out.expires = n(w, "dueDate");
    }
    if (!s(w, "reservationId").empty()) {
        out.reservationId = s(w, "reservationId");
        out.expectedDate = n(w, "expectedDate");
        out.status = s(w, "status");
        out.readyUntil = n(w, "readyUntil");
        out.queuePosition = static_cast<int>(n(w, "queuePosition"));
    }
    out.renewable = b(w, "renewable");
    out.external = b(w, "external");
    out.shelfmark = s(w, "shelfmark");
    out.audience = s(w, "audience");
    out.language = s(w, "language");
    out.extent = s(w, "extent");
    if (w.contains("records") && w["records"].is_array()) out.records = w["records"];
    if (w.contains("loan") && w["loan"].is_object()) out.renewable = b(w["loan"], "renewable");
    return out;
}

std::vector<Book> toBooks(const json& arr) {
    std::vector<Book> out;
    if (arr.is_array())
        for (const auto& w : arr) out.push_back(toBook(w));
    return out;
}

// The library's error, in the app's language.
std::string errOf(const biblo::Result& r) { return trError(r.code, r.error); }

}  // namespace

Core::Core(std::string dataDir, std::string mock, std::string mockDir, std::string agency)
    : dataDir_(std::move(dataDir)), mock_(std::move(mock)) {
    fs::create_directories(dataDir_);
    biblo::Config cfg;
    cfg.stateDir = dataDir_;
    if (const char* cache = std::getenv("BIBLO_LOAN_CACHE_DIR")) cfg.loanCacheDir = cache;
    else cfg.loanCacheDir = std::string(g_get_user_cache_dir()) + "/biblo-kindle";
    cfg.mock = mock_;
    cfg.mockDir = std::move(mockDir);
    cfg.agencyId = std::move(agency);
    client_ = std::make_unique<biblo::Client>(cfg);
}

Core::~Core() = default;

bool Core::loggedIn() const {
    std::lock_guard<std::mutex> l(mutex_);
    return client_->signedIn();
}

std::string Core::agencyId() const {
    std::lock_guard<std::mutex> l(mutex_);
    return s(client_->call("session", json::object()).data, "agencyId");
}

bool Core::login(const std::string& card, const std::string& pin, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("login", {{"card", card}, {"pin", pin}});
    if (!r.ok) err = errOf(r);
    return r.ok;
}

void Core::logout(const std::string& accountId) {
    std::lock_guard<std::mutex> l(mutex_);
    json args = json::object();
    if (!accountId.empty()) args["account"] = accountId;
    client_->call("logout", args);
}

std::vector<Person> Core::people() {
    std::lock_guard<std::mutex> l(mutex_);
    std::vector<Person> out;
    auto r = client_->call("accounts", json::object());
    if (!r.ok) return out;
    for (const auto& a : r.data) out.push_back({s(a, "id"), s(a, "name"), s(a, "card"), b(a, "active")});
    return out;
}

bool Core::switchTo(const std::string& accountId, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("switch_account", {{"id", accountId}});
    if (!r.ok) err = errOf(r);
    return r.ok;
}

bool Core::setLibrary(const std::string& id, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("set_agency", {{"agency", id}});
    if (!r.ok) err = errOf(r);
    return r.ok;
}

std::vector<Library> Core::libraries(std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->agencies();
    std::vector<Library> out;
    if (!r.ok) { err = errOf(r); return out; }
    for (const auto& a : r.data) out.push_back({s(a, "id"), s(a, "name"), s(a, "city")});
    return out;
}

std::vector<Shelf> Core::frontPage(std::string& err) { return shelves("front_page", {{"max", 8}}, err); }
std::vector<Shelf> Core::alwaysAvailable(std::string& err) { return shelves("always_loanable", {{"max", 10}}, err); }
std::vector<Shelf> Core::category(const std::string& id, std::string& err) {
    return shelves("category", {{"id", id}, {"max", 12}}, err);
}

std::vector<std::pair<std::string, std::string>> Core::categories(std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    std::vector<std::pair<std::string, std::string>> out;
    auto r = client_->call("categories", json::object());
    if (!r.ok) { err = errOf(r); return out; }
    for (const auto& c : r.data) out.push_back({s(c, "id"), s(c, "title")});
    return out;
}

std::vector<Shelf> Core::shelves(const std::string& op, const json& args, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call(op, args);
    std::vector<Shelf> out;
    if (!r.ok) { err = errOf(r); return out; }
    for (const auto& sh : r.data.value("shelves", json::array())) {
        Shelf shelf{s(sh, "title"), toBooks(sh.value("items", json::array()))};
        // An e-reader front page: ebooks first, audio-only titles dropped.
        shelf.items.erase(std::remove_if(shelf.items.begin(), shelf.items.end(), [](const Book& bk) {
            return std::find(bk.formats.begin(), bk.formats.end(), "ebook") == bk.formats.end();
        }), shelf.items.end());
        if (shelf.items.size() >= 3) out.push_back(std::move(shelf));
    }
    return out;
}

std::vector<Book> Core::search(const std::string& query, int offset, int& total, std::string& err,
                               const json& filters, const std::string& type) {
    std::lock_guard<std::mutex> l(mutex_);
    json args{{"query", query}, {"offset", offset}, {"limit", 20}};
    if (!type.empty()) args["type"] = type;
    if (filters.is_object() && !filters.empty()) args["filters"] = filters;
    auto r = client_->call("search", args);
    if (!r.ok) { err = errOf(r); return {}; }
    total = static_cast<int>(n(r.data, "total"));
    return toBooks(r.data.value("items", json::array()));
}

std::vector<Suggestion> Core::suggest(const std::string& prefix) {
    std::lock_guard<std::mutex> l(mutex_);
    std::vector<Suggestion> out;
    auto r = client_->call("suggest", {{"query", prefix}});
    if (!r.ok || !r.data.is_array()) return out;
    for (const auto& s : r.data)
        out.push_back({s.value("label", ""), s.value("kind", ""), s.value("query", ""), s.value("type", "")});
    return out;
}

std::optional<Book> Core::work(const std::string& id, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->work(id);
    if (!r.ok) { err = errOf(r); return std::nullopt; }
    return toBook(r.data);
}

std::vector<Book> Core::related(const std::string& url, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("related", {{"url", url}});
    if (!r.ok) { err = errOf(r); return {}; }
    return toBooks(r.data);
}

std::vector<Book> Core::loans(std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->loans();
    if (!r.ok) { err = errOf(r); return {}; }
    return toBooks(r.data);
}

std::vector<Book> Core::reservations(std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->reservations();
    if (!r.ok) { err = errOf(r); return {}; }
    return toBooks(r.data);
}

AccountInfo Core::account(std::string& err, const std::string& accountId) {
    std::lock_guard<std::mutex> l(mutex_);
    AccountInfo a;
    json args = json::object();
    if (!accountId.empty()) args["account"] = accountId;
    auto r = client_->call("account", args);
    if (!r.ok) { err = errOf(r); return a; }
    const json& d = r.data;
    a.id = s(d, "id");
    a.name = s(d, "name");
    a.libraryName = s(d, "agencyName");
    a.cardMasked = s(d, "card");
    a.loans = static_cast<int>(n(d, "loans"));
    a.reservations = static_cast<int>(n(d, "reservations"));
    a.maxReservations = static_cast<int>(n(d, "reservationMax"));
    a.wantToRead = static_cast<int>(n(d, "favorites"));
    a.loanDays = static_cast<int>(n(d, "loanDays"));
    a.blueUsed = static_cast<int>(n(d, "blueUsed"));
    if (n(d, "blueMax") > 0) a.blueMax = static_cast<int>(n(d, "blueMax"));
    if (d.contains("email") && d["email"].is_object()) {
        a.hasEmail = true;
        a.email = s(d["email"], "address");
        a.emailNotify = b(d["email"], "notify");
    }
    if (d.contains("phone") && d["phone"].is_object()) {
        a.hasPhone = true;
        a.phone = s(d["phone"], "number");
        a.phoneNotify = b(d["phone"], "notify");
    }
    if (d.contains("feesOutstanding") && d["feesOutstanding"].is_number()) a.feesOutstanding = d["feesOutstanding"].get<double>();
    a.unreadMessages = static_cast<int>(n(d, "unreadMessages"));
    if (n(d, "pinLength") > 0) a.pinLength = static_cast<int>(n(d, "pinLength"));
    for (const auto& q : d.value("quotas", json::array())) {
        if (s(q, "kind") == "ebook") { a.ebookLoansUsed = (int)n(q, "used"); a.ebookLoansMax = (int)n(q, "max"); }
        if (s(q, "kind") == "audiobook") { a.audioLoansUsed = (int)n(q, "used"); a.audioLoansMax = (int)n(q, "max"); }
    }
    return a;
}

static json withAccount(json args, const std::string& accountId) {
    if (!accountId.empty()) args["account"] = accountId;
    return args;
}

bool Core::borrow(const std::string& id, const std::string& accountId, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("borrow", withAccount({{"id", id}}, accountId));
    if (!r.ok) err = errOf(r);
    return r.ok;
}

bool Core::reserve(const std::string& id, const std::string& accountId, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("reserve", withAccount({{"id", id}}, accountId));
    if (!r.ok) err = errOf(r);
    return r.ok;
}

bool Core::returnLoan(const std::string& loanId, const std::string& accountId, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("return", withAccount({{"loanId", loanId}}, accountId));
    if (!r.ok) err = errOf(r);
    return r.ok;
}

bool Core::setFavorite(const std::string& id, bool on, std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call("favorite", {{"id", id}, {"on", on}});
    if (!r.ok) err = errOf(r);
    return r.ok;
}

std::vector<Message> Core::messages(std::string& err) {
    std::lock_guard<std::mutex> l(mutex_);
    std::vector<Message> out;
    auto r = client_->call("messages", json::object());
    if (!r.ok) { err = errOf(r); return out; }
    for (const auto& m : r.data) out.push_back({s(m, "id"), s(m, "title"), s(m, "body"), n(m, "created"), b(m, "seen")});
    return out;
}

bool Core::loanResource(const std::string& reader, const std::string& path,
                        std::string& bytes, std::string& mediaType) {
    std::lock_guard<std::mutex> lock(mutex_);
    return client_->loanResource(reader, path, bytes, mediaType);
}

json Core::call(const std::string& op, const json& args, std::string& err, std::string* code) {
    std::lock_guard<std::mutex> l(mutex_);
    auto r = client_->call(op, args);
    if (!r.ok) { err = errOf(r); if (code) *code = r.code; return nullptr; }
    return r.data.is_null() ? json::object() : r.data;
}

// ---------------------------------------------------------------- covers

static size_t writeFile(void* p, size_t sz, size_t nmemb, void* f) { return fwrite(p, sz, nmemb, (FILE*)f); }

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
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    fclose(f);
    if (rc != CURLE_OK) { fs::remove(tmp); return false; }
    fs::rename(tmp, path);  // atomic arrival
    return true;
}

std::string Core::coverPath(const Book& bk) {
    if (bk.coverUrl.empty()) return "";
    std::string name = bk.id;
    for (auto& c : name) if (c == ':' || c == '/') c = '_';
    fs::create_directories(dataDir_ + "/covers");
    std::string path = dataDir_ + "/covers/" + name;
    if (fs::exists(path)) return path;
    return fetchFile(bk.coverUrl, path) ? path : "";
}

// "24 Nov 2026", or in Danish "24. nov. 2026".
std::string formatDate(int64_t t) {
    if (t <= 0) return tr("unknown");
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    time_t tt = static_cast<time_t>(t);
    struct tm tmv;
    localtime_r(&tt, &tmv);
    std::string month = tr(months[tmv.tm_mon]);
    time_t now = time(nullptr);
    struct tm nowv;
    localtime_r(&now, &nowv);
    std::string d = std::to_string(tmv.tm_mday) + (i18n::danish() ? ". " : " ") + month;
    // The year only when it isn't this one, as in the KOReader plugin.
    return tmv.tm_year == nowv.tm_year ? d : d + " " + std::to_string(1900 + tmv.tm_year);
}

int daysLeft(int64_t t) {
    // Rounded, as in the KOReader plugin: 5.6 days left is "in 6 days".
    return static_cast<int>(std::floor((t - static_cast<int64_t>(time(nullptr))) / 86400.0 + 0.5));
}
