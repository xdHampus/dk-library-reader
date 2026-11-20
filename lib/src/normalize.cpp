#include "normalize.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace biblo::detail {

std::string str(const json& j, const char* key) {
    if (!j.is_object()) return "";
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return "";
    return it->get<std::string>();
}

bool flag(const json& j, const char* key) {
    if (!j.is_object()) return false;
    auto it = j.find(key);
    return it != j.end() && it->is_boolean() && it->get<bool>();
}

bool flagOr(const json& j, const char* key, bool dflt) {
    const json& v = field(j, key);
    return v.is_boolean() ? v.get<bool>() : dflt;
}

const json& field(const json& j, const char* key) {
    static const json null;
    if (!j.is_object()) return null;
    auto it = j.find(key);
    return it == j.end() ? null : *it;
}

json obj(const json& j, const char* key) {
    const json& v = field(j, key);
    return v.is_object() ? v : json::object();
}

json arr(const json& j, const char* key) {
    const json& v = field(j, key);
    return v.is_array() ? v : json::array();
}

int64_t num(const json& j, const char* key, int64_t dflt) {
    const json& v = field(j, key);
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number_unsigned()) return static_cast<int64_t>(v.get<uint64_t>());
    if (v.is_number_float()) return static_cast<int64_t>(v.get<double>());
    if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        char* end = nullptr;
        long long n = std::strtoll(s.c_str(), &end, 10);
        if (!s.empty() && end && *end == '\0') return n;
    }
    return dflt;
}

double real(const json& j, const char* key, double dflt) {
    const json& v = field(j, key);
    if (v.is_number()) return v.get<double>();
    if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        char* end = nullptr;
        double d = std::strtod(s.c_str(), &end);
        if (!s.empty() && end && *end == '\0') return d;
    }
    return dflt;
}

static json strings(const json& j, const char* key) {
    json out = json::array();
    if (!j.is_object()) return out;
    auto it = j.find(key);
    if (it == j.end() || !it->is_array()) return out;
    for (const auto& v : *it)
        if (v.is_string()) out.push_back(v);
    return out;
}

static std::string join(const json& arr, const char* sep) {
    std::string out;
    for (const auto& v : arr) {
        if (!v.is_string()) continue;
        if (!out.empty()) out += sep;
        out += v.get<std::string>();
    }
    return out;
}

// "Anne Sofie Hammer (f. 1972-02-05)" -> "Anne Sofie Hammer". The catalogue
// disambiguates people with birth dates; a reader's list has no use for them.
std::string cleanName(std::string n) {
    auto p = n.find(" (");
    if (p != std::string::npos && n.back() == ')') n.erase(p);
    return n;
}

static json cleanNames(const json& arr) {
    json out = json::array();
    for (const auto& v : arr)
        if (v.is_string()) out.push_back(cleanName(v.get<std::string>()));
    return out;
}

std::string formatOf(const json& mt) {
    std::string c = str(mt, "category");
    if (c == "EBOOKS") return "ebook";
    if (c == "AUDIO_BOOKS_ONLINE" || c == "AUDIO_BOOKS") return "audiobook";
    if (c == "PODCASTS") return "podcast";
    return "other";
}

// The work's formats in a stable order, ebook first: this is an e-reader app.
static json formatsOf(const json& materialTypes) {
    bool e = false, a = false, p = false, o = false;
    if (materialTypes.is_array())
        for (const auto& mt : materialTypes) {
            auto f = formatOf(mt);
            e |= f == "ebook"; a |= f == "audiobook"; p |= f == "podcast"; o |= f == "other";
        }
    json out = json::array();
    if (e) out.push_back("ebook");
    if (a) out.push_back("audiobook");
    if (p) out.push_back("podcast");
    if (o) out.push_back("other");
    return out;
}

int64_t parseTime(const std::string& s) {
    int Y, M, D, h = 0, m = 0, sec = 0;
    if (std::sscanf(s.c_str(), "%d-%d-%d", &Y, &M, &D) != 3) return 0;
    auto t = s.find('T');
    int64_t offset = 0;
    if (t != std::string::npos) {
        std::sscanf(s.c_str() + t + 1, "%d:%d:%d", &h, &m, &sec);
        // Offset: trailing Z, or +HH:MM / -HH:MM after the time.
        auto z = s.find_first_of("Z+-", t + 1);
        if (z != std::string::npos && s[z] != 'Z') {
            // +HH:MM, +HHMM or +HH
            std::string digits;
            for (size_t i = z + 1; i < s.size() && digits.size() < 4; ++i)
                if (std::isdigit(static_cast<unsigned char>(s[i]))) digits.push_back(s[i]);
                else if (s[i] != ':') break;
            int oh = digits.size() >= 2 ? std::stoi(digits.substr(0, 2)) : 0;
            int om = digits.size() == 4 ? std::stoi(digits.substr(2, 2)) : 0;
            offset = (oh * 3600 + om * 60) * (s[z] == '-' ? -1 : 1);
        }
    }
    std::tm tm{};
    tm.tm_year = Y - 1900;
    tm.tm_mon = M - 1;
    tm.tm_mday = D;
    tm.tm_hour = h;
    tm.tm_min = m;
    tm.tm_sec = sec;
    return static_cast<int64_t>(timegm(&tm)) - offset;
}

std::string isoTime(int64_t t) {
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    gmtime_r(&tt, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

static void setIf(json& out, const char* key, const std::string& v) {
    if (!v.empty()) out[key] = v;
}

// ShelfmarkDto -> "83 Hansen": its display form, else number and name.
static std::string shelfmark(const json& sm) {
    std::string out = str(sm, "display");
    if (out.empty()) {
        out = str(sm, "number");
        std::string name = str(sm, "name");
        if (!name.empty()) out += " " + name;
    }
    while (!out.empty() && out.front() == ' ') out.erase(0, 1);
    return out;
}

// The first series a work belongs to, or null.
static json seriesOf(const json& w, bool withId) {
    const json list = arr(w, "series");
    if (list.empty()) return json();
    const json& s = list[0];
    json out{{"title", str(s, "title")}};
    if (withId) out["id"] = str(s, "seriesId");
    setIf(out, "number", str(s, "numberInSeries"));
    return out;
}

json workLight(const json& w) {
    json out;
    out["id"] = str(w, "id");
    out["title"] = str(w, "title");
    out["creators"] = cleanNames(strings(w, "creators"));
    out["creator"] = join(out["creators"], ", ");
    setIf(out, "cover", str(w, "coverUrl"));
    setIf(out, "year", str(w, "workYear"));
    setIf(out, "publisher", str(w, "publisher"));
    out["formats"] = formatsOf(arr(w, "materialTypes"));
    out["format"] = out["formats"].empty() ? "other" : out["formats"][0];
    out["blue"] = flag(w, "hasRecordWithBlueTitle");
    json series = seriesOf(w, false);
    if (!series.is_null()) out["series"] = series;
    return out;
}

json works(const json& arr) {
    json out = json::array();
    if (arr.is_array())
        for (const auto& w : arr) out.push_back(workLight(w));
    return out;
}

json workFull(const json& w, const json& statusList) {
    json out = workLight(w);
    const json details = obj(w, "details");
    setIf(out, "year", str(details, "year"));
    setIf(out, "publisher", str(details, "publisher"));
    setIf(out, "description", str(w, "abstract"));
    setIf(out, "originalTitle", str(details, "originalTitle"));
    setIf(out, "extent", str(details, "extent"));
    json langs = strings(details, "languages");
    if (!langs.empty()) out["language"] = join(langs, ", ");
    setIf(out, "shelfmark", shelfmark(field(details, "shelfmark")));
    json audience = strings(details, "audience");
    if (!audience.empty()) out["audience"] = join(audience, ", ");
    out["subjects"] = strings(w, "subjects");
    out["genre"] = strings(details, "genre");

    // Series: the full DTO also has the series' id.
    json series = seriesOf(w, true);
    if (!series.is_null()) out["series"] = series;

    // Manifestations. The ebook edition is the one an e-reader borrows.
    json records = json::array();
    for (const auto& r : arr(w, "variations")) {
        json rec{{"recordId", str(r, "recordId")},
                 {"format", formatOf(obj(r, "materialType"))},
                 {"title", str(r, "title")},
                 {"blue", flag(r, "blueTitle")}};
        setIf(rec, "isbn", str(r, "isbn"));
        setIf(rec, "year", str(r, "year"));
        setIf(rec, "edition", str(r, "edition"));
        setIf(rec, "extent", str(r, "extent"));
        setIf(rec, "cover", str(r, "coverUrl"));
        setIf(rec, "originalTitle", str(r, "originalTitle"));
        if (r.contains("publisher") && r["publisher"].is_array() && !r["publisher"].empty())
            rec["publisher"] = join(r["publisher"], ", ");
        if (r.contains("numberOfPages") && r["numberOfPages"].is_number()) rec["pages"] = r["numberOfPages"];
        json langs = strings(r, "languages");
        if (!langs.empty()) rec["language"] = join(langs, ", ");
        json people = json::array();
        for (const auto& c : arr(r, "contributors")) {
            std::string roles = join(arr(c, "roles"), ", ");
            people.push_back(cleanName(str(c, "name")) + (roles.empty() ? "" : " (" + roles + ")"));
        }
        if (!people.empty()) rec["contributors"] = people;
        json audience = strings(r, "audience");
        if (!audience.empty()) rec["audience"] = join(audience, ", ");
        json notes = strings(r, "notes");
        if (!notes.empty()) rec["notes"] = notes;
        setIf(rec, "shelfmark", shelfmark(field(r, "shelfmark")));
        // Where the edition comes from ("eReolen", "eReolen Global") and,
        // for one read elsewhere (eReolen Global is OverDrive's Libby), its link.
        json sources = strings(r, "source");
        if (!sources.empty()) rec["source"] = join(sources, ", ");
        setIf(rec, "onlineUrl", str(obj(obj(r, "webAccess"), "externalAccess"), "url"));
        records.push_back(rec);
    }
    out["records"] = records;
    for (const auto& rec : records) {
        if (rec["format"] == "ebook") {
            out["materialId"] = rec["recordId"];
            if (rec.contains("isbn")) out["isbn"] = rec["isbn"];
            if (rec["blue"].get<bool>()) out["blue"] = true;
            break;
        }
    }
    if (!out.contains("materialId") && !records.empty()) out["materialId"] = records[0]["recordId"];
    if (!out.contains("cover"))
        for (const auto& rec : records)
            if (rec.contains("cover")) { out["cover"] = rec["cover"]; break; }

    // Related lists (author, series, recommendations, ...): API paths the
    // client can open with the "related" operation.
    json related = json::array();
    for (const auto& l : arr(w, "related")) {
        std::string type = str(l, "type");
        if (type == "NARRATOR") continue;  // audiobook readers; not useful on an e-reader
        related.push_back({{"type", type}, {"title", str(l, "title")}, {"url", str(l, "url")}});
    }
    out["related"] = related;

    // Availability per format, from material-type-status.
    json avail = json::array();
    if (statusList.is_array())
        for (const auto& s : statusList) {
            if (str(s, "source") == "physical") continue;
            avail.push_back({{"format", formatOf(obj(s, "materialType"))},
                             {"available", flag(s, "available")},
                             {"reservable", flag(s, "reservable")},
                             {"blue", flag(s, "blueTitle")},
                             {"online", str(s, "source") == "web"}});
        }
    out["availability"] = avail;
    for (const auto& a : avail)
        if (a["format"] == "ebook" && a["blue"].get<bool>()) out["blue"] = true;
    // An e-book offered only on the web (eReolen Global): Biblo neither lends
    // it nor has a sample; the official app sends the patron to its link.
    bool digitalEbook = false, webEbook = false;
    for (const auto& a : avail)
        if (a["format"] == "ebook") (a["online"].get<bool>() ? webEbook : digitalEbook) = true;
    if (webEbook && !digitalEbook)
        for (const auto& rec : records)
            if (rec["format"] == "ebook" && rec.contains("onlineUrl")) {
                out["online"] = {{"url", rec["onlineUrl"]}, {"source", rec.value("source", "")}};
                break;
            }
    return out;
}

json loan(const json& l) {
    const json rec = obj(l, "record");
    json out;
    out["loanId"] = str(l, "id");
    out["materialId"] = str(rec, "recordId");
    out["workId"] = str(rec, "workId");
    out["title"] = str(rec, "title");
    out["creator"] = cleanName(str(rec, "author"));
    setIf(out, "cover", str(rec, "coverUrl"));
    setIf(out, "year", str(rec, "publishYear"));
    setIf(out, "isbn", str(rec, "isbn"));
    out["format"] = formatOf(obj(rec, "materialType"));
    out["blue"] = flag(rec, "blueTitle");
    out["loanDate"] = parseTime(str(l, "loanDate"));
    out["dueDate"] = parseTime(str(l, "dueDate"));
    out["renewable"] = flag(l, "isRenewable");
    return out;
}

json reservation(const json& r) {
    const json d = obj(r, "details");
    json out;
    out["reservationId"] = str(r, "id");
    out["materialId"] = str(d, "recordId");
    out["workId"] = str(d, "workId");
    out["title"] = str(d, "title");
    out["creator"] = cleanName(str(d, "author"));
    setIf(out, "cover", str(d, "coverUrl"));
    out["format"] = formatOf(obj(d, "materialType"));
    // "ready": it can be borrowed now (until readyUntil); "waiting": in the queue.
    out["status"] = str(r, "state") == "READY_FOR_PICKUP" ? "ready" : "waiting";
    out["blue"] = flag(d, "blueTitle");
    out["reservationDate"] = parseTime(str(r, "reservationDate"));
    if (r.contains("claim") && r["claim"].is_object()) {
        out["claimId"] = str(r["claim"], "id");
        out["readyUntil"] = parseTime(str(r["claim"], "availableUntil"));
    }
    if (r.contains("physical") && r["physical"].is_object() && r["physical"].contains("numberInQueue") &&
        r["physical"]["numberInQueue"].is_number())
        out["queuePosition"] = r["physical"]["numberInQueue"];
    if (r.contains("digital") && r["digital"].is_object())
        out["expectedDate"] = parseTime(str(r["digital"], "loanDate"));
    return out;
}

json agency(const json& a) {
    json out{{"id", str(a, "id")}, {"name", str(a, "name")}};
    if (a.contains("address") && a["address"].is_object()) setIf(out, "city", str(a["address"], "city"));
    return out;
}

}  // namespace biblo::detail
