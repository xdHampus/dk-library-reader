// The anonymous operations: libraries, content pages, search, works,
// related lists and samples.
#include <filesystem>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>

#include "impl.h"
#include "normalize.h"

namespace biblo::detail {

std::string formatArg(const json& a) {
    std::string f = str(a, "format");
    if (f == "audio" || f == "mp3") f = "audiobook";
    if (f == "epub" || f.empty()) f = "ebook";
    return f;
}

// A page's elements are links; each shelf has to be fetched ("hydrated").
static bool isShelf(const json& el) {
    std::string type = str(el, "type");
    bool works = type.find("MaterialGrid") != std::string::npos ||
                 type.find("MaterialSlider") != std::string::npos ||
                 type == "AppContentElementRecommendation";
    return works && el.contains("link");
}

json ClientImpl::hydrateShelves(const json& elements, int max) {
    // All at once first: `max` of them, and a few spare for shelves that
    // come back empty.
    std::vector<std::string> urls;
    for (const auto& el : elements)
        if (isShelf(el) && static_cast<int>(urls.size()) < max + 2) urls.push_back(str(field(el, "link"), "url"));
    prefetchUrls(urls);
    json shelves = json::array();
    for (const auto& el : elements) {
        if (static_cast<int>(shelves.size()) >= max) break;
        if (!isShelf(el)) continue;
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

Result ClientImpl::page(const std::string& url, int max) {
    json raw;
    Result r = getUrl(url, raw);
    if (!r.ok) return r;
    const json d = obj(raw, "data");
    json out{{"title", str(d, "title")}, {"subtitle", str(d, "subtitle")},
             {"shelves", hydrateShelves(arr(d, "elements"), max)}};
    return Result::success(out);
}

Result ClientImpl::knownPage(const char* which, int max) {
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

Result ClientImpl::rawWork(const std::string& id, json& work, json& record, const std::string& want) {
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

// Samples go to <stateDir>/samples; without a state directory, to a
// per-user cache directory (never a shared, predictable /tmp path).
std::string ClientImpl::sampleDir() const {
    std::string dir;
    if (!cfg.stateDir.empty()) dir = cfg.stateDir + "/samples";
    else if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) dir = std::string(xdg) + "/biblo/samples";
    else if (const char* home = std::getenv("HOME"); home && *home) dir = std::string(home) + "/.cache/biblo/samples";
    else dir = "/tmp/biblo-samples-" + std::to_string(::getuid());
    return ensurePrivateDir(dir) ? dir : "";
}

json ClientImpl::downloadIndex(const std::string& dir) const {
    json index = json::parse(readFile(dir + "/index.json"), nullptr, false);
    return index.is_object() ? index : json::object();
}

bool ClientImpl::saveDownloadIndex(const std::string& dir, const json& index) const {
    return writeFileAtomic(dir + "/index.json", index.dump(), true);
}

Result ClientImpl::fetchFile(const std::string& url, const std::string& path, const std::string& fixture) {
    std::string body;
    if (mockAll()) {
        // Offline: the fixture, handed over in steps so progress shows.
        body = readFile(fixture);
        if (body.empty()) return Result::fail("offline", "No offline file for this download");
        const int64_t total = static_cast<int64_t>(body.size());
        for (int step = 1; step <= 8; ++step)
            if (progress && !progress(total * step / 8, total))
                return Result::fail("cancelled", "The download was stopped");
    } else {
        std::string err = downloader(url, body);
        if (err == kCancelled) return Result::fail("cancelled", "The download was stopped");
        if (!err.empty()) return Result::fail("network", "Could not download the file: " + err);
    }
    if (!writeFileAtomic(path, body)) return Result::fail("internal", "Could not save the file");
    return Result::success(json::object());
}

void ClientImpl::registerCatalogueOps() {
    define("agencies", [this](const json&) {
        json raw;
        Result r = get("v1/agencies", {}, raw);
        if (!r.ok) return r;
        json out = json::array();
        for (const auto& a : arr(raw, "data")) out.push_back(agency(a));
        std::sort(out.begin(), out.end(), [](const json& x, const json& y) {
            return x["name"].get<std::string>() < y["name"].get<std::string>();
        });
        return Result::success(out);
    });

    define("agency", [this](const json& a) {
        std::string id = strArg(a, "agency");
        if (id.empty()) id = agencyId();
        if (id.empty()) return needAgency();
        json raw;
        Result r = get("v1/agencies/" + id, {}, raw);
        if (!r.ok) return r;
        json out = agency(obj(raw, "data"));
        json cfgRaw;
        if (get("v1/agencies/" + id + "/configuration", {}, cfgRaw).ok) {
            const json d = obj(cfgRaw, "data");
            const json days = field(obj(d, "loans"), "digitalLoanDuration");
            if (days.is_number()) out["loanDays"] = days;
            std::string logo = str(obj(d, "preferences"), "municipalityLogoUrl");
            if (!logo.empty()) out["logo"] = logo;
        }
        return Result::success(out);
    });

    define("front_page", [this](const json& a) { return knownPage("explore", intArg(a, "max", 8)); });
    define("always_loanable", [this](const json& a) { return knownPage("alwaysLoanable", intArg(a, "max", 8)); });
    define("page", [this](const json& a) { return page(strArg(a, "url"), intArg(a, "max", 8)); });

    define("categories", [this](const json&) {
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
    });

    define("category", [this](const json& a) {
        if (agencyId().empty()) return needAgency();
        std::string id = strArg(a, "id");
        json raw;
        // The list carries every category's elements already; one request.
        Result r = get(agencyPath("content/categories"), {}, raw);
        if (!r.ok) return r;
        for (const auto& c : arr(raw, "data")) {
            if (str(c, "id") != id) continue;
            json out{{"title", str(c, "title")}, {"shelves", hydrateShelves(arr(c, "elements"), intArg(a, "max", 8))}};
            return Result::success(out);
        }
        return Result::fail("not_found", "No such category");
    });

    define("search", [this](const json& a) {
        if (agencyId().empty()) return needAgency();
        std::string q = strArg(a, "query");
        if (q.empty()) return Result::fail("rejected", "Nothing to search for");
        int offset = intArg(a, "offset", 0), limit = intArg(a, "limit", 20);
        std::vector<std::pair<std::string, std::string>> query{
            {"q", q}, {"offset", std::to_string(offset)}, {"limit", std::to_string(limit)}};
        std::string type = strArg(a, "type");
        query.emplace_back("type", type.empty() ? "all" : type);
        // Optional facet filters: { filters = { materialTypesGeneral = {"e-bøger"} } }
        const json filters = obj(a, "filters");
        for (const auto& [k, v] : filters.items())
            for (const auto& item : v.is_array() ? v : json::array({v}))
                if (item.is_string()) query.emplace_back(k, item.get<std::string>());
        json raw;
        Result r = get(agencyPath("search/works"), query, raw);
        if (!r.ok) return r;
        if (offset == 0) rememberSearch(q);
        const json d = obj(raw, "data");
        return Result::success({{"total", num(d, "hitcount", 0)}, {"offset", offset},
                                {"items", detail::works(arr(d, "works"))}});
    });

    define("suggest", [this](const json& a) {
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
            std::string query = queryValue(url, "q"), type = queryValue(url, "type");
            std::string kind = type == "creator" ? "author" : type;
            out.push_back({{"title", title}, {"label", label}, {"kind", kind},
                           {"query", query.empty() ? label : query}, {"type", type}, {"url", url}});
        }
        return Result::success(out);
    });

    // Search filters (Biblo's "Tilpas"): [{id, name, values: [{key, term}]}].
    // The keys go back into search as { filters = { <id> = {<key>, ...} } }.
    define("facets", [this](const json& a) {
        if (agencyId().empty()) return needAgency();
        json raw;
        Result r = get(agencyPath("search/facets"), {{"q", strArg(a, "query")}, {"valuesLimit", "8"}}, raw);
        if (!r.ok) return r;
        json out = json::array();
        for (const auto& f : arr(obj(raw, "data"), "facets")) {
            json values = json::array();
            for (const auto& v : arr(f, "values")) values.push_back({{"key", str(v, "key")}, {"term", str(v, "term")}});
            out.push_back({{"id", str(f, "id")}, {"name", str(f, "name")}, {"values", values}});
        }
        return Result::success(out);
    });

    define("recent_searches", [this](const json&) { return Result::success(recentSearches()); });

    define("work", [this](const json& a) {
        if (agencyId().empty()) return needAgency();
        std::string id = strArg(a, "id");
        if (id.empty()) return Result::fail("rejected", "No title given");
        json raw, status;
        warm(signedIn() ? std::vector<std::string>{"v1/user/favorites", agencyPath("account/loans"),
                                                    agencyPath("account/reservations")}
                        : std::vector<std::string>{},
             {agencyPath("works/" + id), agencyPath("works/" + id + "/material-type-status")});
        Result r = get(agencyPath("works/" + id), {}, raw);
        if (!r.ok) return r;
        get(agencyPath("works/" + id + "/material-type-status"), {}, status);  // optional
        json w = workFull(obj(raw, "data"), arr(status, "data"));
        // The title exists, but not for this municipality's patrons.
        if (flagOr(raw, "isExternal", false)) w["external"] = true;
        if (!signedIn()) return Result::success(w);
        // The patrons' own relationship to the title: want-to-read is the
        // active account's; loans and reservations anyone's on the device,
        // each tagged with whose it is.
        std::vector<std::string> favs;
        if (backend->favoriteIds(favs).ok && std::find(favs.begin(), favs.end(), id) != favs.end())
            w["favorite"] = true;
        for (const auto& accEntry : visibleAccounts()) {
            asAccount(str(accEntry, "id"), [&]() {
                warm({agencyPath("account/loans"), agencyPath("account/reservations")});  // the others on the device
                json list;
                const auto loans = patronLoans();
                if (loans.ok)
                    for (const auto& l : loans.data)
                        if (str(l, "workId") == id && !w.contains("loan")) {
                            w["loan"] = l;
                            w["loan"]["account"] = accountTag();
                        }
                if (patronList("reservations", list).ok)
                    for (const auto& res : list)
                        if (str(field(res, "details"), "workId") == id && !w.contains("reservation")) {
                            w["reservation"] = reservation(res);
                            w["reservation"]["account"] = accountTag();
                        }
                return Result::success(nullptr);
            });
        }
        return Result::success(w);
    });

    // Any related-works link from a Work (author, series, recommendations) or
    // a search suggestion.
    define("related", [this](const json& a) {
        json raw;
        Result r = getUrl(strArg(a, "url"), raw);
        if (!r.ok) return r;
        const json d = field(raw, "data");
        return Result::success(d.is_object() ? detail::works(arr(d, "works")) : detail::works(d));
    });

    // A title's free sample, saved locally: the e-book's (an ordinary EPUB)
    // or, with format "audiobook", the audiobook's (MP3).
    define("sample", [this](const json& a) {
        if (agencyId().empty()) return needAgency();
        std::string fmt = formatArg(a);
        json work, rec;
        Result r = rawWork(strArg(a, "id"), work, rec, fmt);
        if (!r.ok) return r;
        std::string ext = fmt == "audiobook" ? "mp3" : "epub";
        std::string recordId = str(rec, "recordId");
        json raw;
        r = get(agencyPath("records/" + recordId + "/sample"), {{"format", ext}}, raw);
        // Offline data has few sample links; the offline file stands in for any.
        bool offline = !r.ok && mockAll() && r.code == "offline";
        // The server's 404 means there is no sample, not that the title is gone.
        if (!r.ok && r.code == "not_found") {
            if (!str(obj(obj(rec, "webAccess"), "externalAccess"), "url").empty())
                return Result::fail("online_only", "This e-book is borrowed and read in the Libby app (eReolen Global), not in Biblo");
            return Result::fail("no_sample", "This title has no sample");
        }
        if (!r.ok && !offline) return r;
        std::string url = offline ? "offline:" + recordId : str(obj(raw, "data"), "sampleUrl");
        if (url.empty()) return Result::fail("no_sample", "This title has no sample");
        std::string dir = sampleDir();
        if (dir.empty()) return Result::fail("internal", "No private directory to save the sample in");
        std::string name = safeFileName(str(rec, "isbn"));
        if (name.empty()) name = safeFileName(recordId);
        if (name.empty()) name = "sample";
        std::string path = dir + "/" + name + "." + ext;
        json creators = arr(work, "creators");
        std::string creator = !creators.empty() && creators[0].is_string() ? creators[0].get<std::string>() : "";
        if (!fileExists(path)) {
            r = fetchFile(url, path, cfg.mockDir + "/samples/offline-sample." + ext);
            if (!r.ok) return r;
        }
        json index = downloadIndex(dir);
        std::string file = name + "." + ext;
        if (!index.contains(file)) {
            std::error_code ec;
            auto size = std::filesystem::file_size(path, ec);
            index[file] = {{"kind", "sample"}, {"id", strArg(a, "id")}, {"format", fmt},
                           {"title", str(work, "title")}, {"creator", creator},
                           {"size", ec ? 0 : static_cast<int64_t>(size)}, {"savedAt", now()}};
            saveDownloadIndex(dir, index);
        }
        return Result::success({{"path", path}, {"url", url}, {"format", fmt}, {"title", str(work, "title")},
                                {"creator", creator}});
    });

    define("prefetch", [this](const json& a) { return prefetchFiles(http, field(a, "files")); });

    define("downloads", [this](const json& a) {
        std::string dir = sampleDir();
        json out = json::array();
        if (dir.empty()) return Result::success(out);
        std::string only = strArg(a, "id");
        const json index = downloadIndex(dir);
        for (auto& [file, d] : index.items()) {
            if (!d.is_object() || (!only.empty() && str(d, "id") != only)) continue;
            std::string path = dir + "/" + file;
            if (safeFileName(file) != file || !fileExists(path)) continue;
            json item = d;
            item["path"] = path;
            out.push_back(item);
        }
        std::sort(out.begin(), out.end(), [](const json& x, const json& y) {
            return x.value("savedAt", int64_t(0)) > y.value("savedAt", int64_t(0));
        });
        return Result::success(out);
    });

    // Only files the index lists, by the exact path `downloads` gave.
    define("delete_download", [this](const json& a) {
        std::string dir = sampleDir(), path = strArg(a, "path");
        std::string prefix = dir + "/";
        if (dir.empty() || path.compare(0, prefix.size(), prefix) != 0)
            return Result::fail("not_found", "No such download");
        std::string file = path.substr(prefix.size());
        json index = downloadIndex(dir);
        if (safeFileName(file) != file || !index.contains(file))
            return Result::fail("not_found", "No such download");
        std::error_code ec;
        std::filesystem::remove(path, ec);
        index.erase(file);
        if (ec || !saveDownloadIndex(dir, index)) return Result::fail("internal", "Could not delete the file");
        return Result::success(json::object());
    });
}

}  // namespace biblo::detail
