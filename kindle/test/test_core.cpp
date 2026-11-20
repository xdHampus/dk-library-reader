// Unit tests for the Kindle app's data layer and text helpers. Core runs
// against libbiblo's offline fixtures (mock "all"); nothing goes online.
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <glib.h>

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <string>

#include "async.h"
#include "core.h"
#include "downloads.h"
#include "i18n.h"
#include "reader_settings.h"
#include "text.h"

using biblo::json;
namespace fs = std::filesystem;

namespace {

std::string g_tmp;

// Switches the app language for one test.
void language(const char* lang) {
    setenv("BIBLO_LANG", lang, 1);
    i18n::init(g_tmp);
}

// 2026-11-24 12:00 UTC.
const int64_t kNov24 = 1795521600;

}  // namespace

int main(int argc, char** argv) {
    setenv("TZ", "UTC", 1);
    tzset();
    char tmpl[] = "/tmp/biblo-kindle-test-XXXXXX";
    g_tmp = mkdtemp(tmpl);
    language("en");
    doctest::Context ctx(argc, argv);
    int rc = ctx.run();
    bg::shutdown();
    std::error_code ec;
    fs::remove_all(g_tmp, ec);
    return rc;
}

TEST_CASE("formatDate: day and month, the year only when it isn't this one") {
    const int64_t sameYear = kNov24 - 30 * 86400;  // late October 2026
    language("en");
    CHECK(formatDate(kNov24, sameYear) == "24 Nov");
    CHECK(formatDate(kNov24, kNov24 + 60 * 86400) == "24 Nov 2026");  // seen from 2027
    language("da");
    CHECK(formatDate(kNov24, sameYear) == "24. nov.");
    CHECK(formatDate(kNov24 + 150 * 86400, sameYear) == "23. apr. 2027");
    CHECK(formatDate(1779192000, sameYear) == "19. maj");  // May has no abbreviation point
    CHECK(formatDate(0, sameYear) == "ukendt");
    language("en");
    CHECK(formatDate(-5, sameYear) == "unknown");
}

TEST_CASE("daysLeft rounds to the nearest day, half a day up") {
    const int64_t now = kNov24, half = 43200;
    CHECK(daysLeft(now, now) == 0);
    CHECK(daysLeft(now + half - 1, now) == 0);
    CHECK(daysLeft(now + half, now) == 1);
    CHECK(daysLeft(now + 5 * 86400 + half + 3600, now) == 6);  // 5.6 days: "in 6 days"
    CHECK(daysLeft(now - half, now) == 0);
    CHECK(daysLeft(now - half - 1, now) == -1);
    CHECK(daysLeft(now - 3 * 86400, now) == -3);
}

TEST_CASE("toBook: a work with its loan, owner and availability") {
    json w = {
        {"id", "work-of:870970-basis:1"}, {"title", "1984"}, {"creator", "George Orwell"}, {"year", "1949"},
        {"formats", {"ebook", "audiobook", 7}}, {"series", {{"title", "Klassikere"}, {"number", "3"}}},
        {"availability", {{{"format", "audiobook"}, {"available", true}},
                          {{"format", "ebook"}, {"available", false}, {"reservable", true}}}},
        {"loan", {{"loanId", "L1"}, {"loanDate", 100}, {"dueDate", 200}, {"renewable", true},
                  {"account", {{"id", "a2"}, {"name", "Mikkel Jensen"}}}}},
        {"reservation", {{"reservationId", "R1"}, {"expectedDate", 300}, {"account", {{"id", "a3"}}}}},
        {"records", {{{"format", "ebook"}}}},
    };
    Book b = detail::toBook(w);
    CHECK(b.id == "work-of:870970-basis:1");
    CHECK(b.author == "George Orwell");
    CHECK(b.formats == std::vector<std::string>{"ebook", "audiobook"});  // non-strings dropped
    CHECK(b.series == "Klassikere, 3");
    CHECK(b.availability == "reservable");  // the e-book's, not the audiobook's
    CHECK(b.loanId == "L1");
    CHECK(b.loanDate == 100);
    CHECK(b.expires == 200);
    CHECK(b.renewable);
    CHECK(b.ownerId == "a2");  // the loan's owner wins over the reservation's
    CHECK(b.ownerName == "Mikkel Jensen");
    CHECK(b.reservationId == "R1");
    CHECK(b.expectedDate == 300);
    CHECK(b.records.size() == 1);
}

TEST_CASE("toBook: loan and reservation documents") {
    Book loan = detail::toBook({{"loanId", "L2"}, {"workId", "w2"}, {"dueDate", 500}, {"renewable", true},
                                {"account", {{"id", "a1"}, {"name", "Anne"}}}});
    CHECK(loan.id == "w2");  // workId when there is no id
    CHECK(loan.loanId == "L2");
    CHECK(loan.expires == 500);
    CHECK(loan.renewable);
    CHECK(loan.ownerName == "Anne");

    Book res = detail::toBook({{"reservationId", "R2"}, {"workId", "w3"}, {"status", "ready"},
                               {"readyUntil", 900}, {"queuePosition", 4},
                               {"reservation", {{"account", {{"id", "a4"}, {"name", "Bo"}}}}}});
    CHECK(res.reservationId == "R2");
    CHECK(res.status == "ready");
    CHECK(res.readyUntil == 900);
    CHECK(res.queuePosition == 4);
    CHECK(res.ownerId == "a4");  // no loan, so the reservation's owner
}

TEST_CASE("toBook and toBooks survive documents of the wrong shape") {
    Book b = detail::toBook({{"title", 5}, {"formats", "ebook"}, {"series", "x"}, {"loan", 3},
                             {"availability", {1, "x"}}, {"records", "none"}, {"related", {{{"type", 1}}}}});
    CHECK(b.title.empty());
    CHECK(b.formats.empty());
    CHECK(b.series.empty());
    CHECK(b.loanId.empty());
    CHECK(b.records.empty());
    CHECK(detail::toBooks(json::array({1, "x", json::object({{"id", "ok"}})})).size() == 1);
    CHECK(detail::toBooks("nope").empty());
}

TEST_CASE("toShelves keeps e-books only and shelves of three or more") {
    auto item = [](const std::string& id, std::vector<std::string> formats) {
        return json{{"id", id}, {"formats", formats}};
    };
    json data = {{"shelves", {
        {{"title", "Four, one audio-only"}, {"items", {item("a", {"ebook"}), item("b", {"audiobook"}),
                                                      item("c", {"ebook", "audiobook"}), item("d", {"ebook"})}}},
        {{"title", "Two e-books"}, {"items", {item("e", {"ebook"}), item("f", {"ebook"}), item("g", {"podcast"})}}},
        {{"title", "Not a list"}, {"items", "x"}},
        "junk",
    }}};
    auto shelves = detail::toShelves(data);
    REQUIRE(shelves.size() == 1);
    CHECK(shelves[0].title == "Four, one audio-only");
    REQUIRE(shelves[0].items.size() == 3);
    CHECK(shelves[0].items[1].id == "c");
    CHECK(detail::toShelves(json::array()).empty());
    CHECK(detail::toShelves({{"shelves", 3}}).empty());
}

TEST_CASE("Core against the offline fixtures") {
    language("en");
    Core core(g_tmp + "/core", "all", KINDLE_MOCK_DIR, "746100");
    CHECK(core.mockMode() == "all");
    CHECK(core.agencyId() == "746100");
    std::string err;
    auto front = core.frontPage(err);
    CHECK(err.empty());
    REQUIRE(!front.empty());
    for (const auto& sh : front) {
        CHECK(sh.items.size() >= 3);
        for (const auto& b : sh.items)
            CHECK(std::find(b.formats.begin(), b.formats.end(), "ebook") != b.formats.end());
    }
    int total = 0;
    auto hits = core.search("orwell", 0, total, err);
    CHECK(err.empty());
    CHECK(total > 0);
    CHECK(!hits.empty());

    CHECK(!core.loggedIn());
    CHECK(core.login("0101231234", "1234", err));  // a demo card in the fixtures
    CHECK(core.loggedIn());
    auto loans = core.loans(err);
    CHECK(err.empty());
    CHECK(!loans.empty());
    for (const auto& b : loans) CHECK(!b.loanId.empty());
    AccountInfo a = core.account(err);
    CHECK(a.loanDays == 30);
    CHECK(a.ebookLoansMax > 0);
}

TEST_CASE("text helpers") {
    CHECK(kroner(30) == "30 kr");
    CHECK(kroner(12.5) == "12,50 kr");
    CHECK(kroner(0.25) == "0,25 kr");
    CHECK(titleCase("george orwell") == "George Orwell");
    CHECK(titleCase("anne-marie ørsted") == "Anne-Marie Ørsted");
    CHECK(titleCase("") == "");
    CHECK(firstName("Anne Jensen") == "Anne");
    CHECK(firstName("Cher") == "Cher");
    Book b;
    b.title = "Kammerat Napoleon: en/fabel?";
    CHECK(sampleBase(b) == "Sample - Kammerat Napoleon_ en_fabel_");
    b.title = "Søster";
    CHECK(sampleBase(b) == "Sample - Søster");
    b.title = std::string(200, 'x');
    CHECK(sampleBase(b).size() == 120);
}

TEST_CASE("i18n: possessive, placeholders and error fallbacks") {
    language("en");
    CHECK(possessive("Anne") == "Anne's");
    CHECK(trf("Page %1 of %2", {1LL, 3LL}) == "Page 1 of 3");
    CHECK(trf("%1 of %2", {std::string("%2"), std::string("x")}) == "%2 of x");  // a value is not re-substituted
    CHECK(trError("quota", "Loan limit reached (11251)") == "Loan limit reached (11251)");  // English keeps the library's text
    CHECK(trError("quota", "") == "You've used all your loans for now.");
    CHECK(trError("no_such_code", "") == "Something went wrong.");
    language("da");
    CHECK(possessive("Anne") == "Annes");
    CHECK(possessive("Klaus") == "Klaus'");
    CHECK(trf("Page %1 of %2", {2LL, 5LL}) == "Side 2 af 5");
    CHECK(trError("quota", "Loan limit reached") == "Din lånekvote er opbrugt.");
    CHECK(trError("reader_recheck", "Connect to check whether this loan was renewed") ==
          "Gå online for at tjekke, om lånet blev fornyet.");
    CHECK(trError("reader_download", "Couldn't download the e-book") == "Kunne ikke hente e-bogen.");
    CHECK(trError("reader_format", "Couldn't open the downloaded e-book") ==
          "Kunne ikke åbne den hentede e-bog.");
    CHECK(trError("reader_auth", "Couldn't sign in to the Biblo reader") ==
          "Kunne ikke logge ind i Biblos læser.");
    CHECK(trError("reader_checkout", "Open this loan once in the Biblo app, then try again") ==
          "Åbn først lånet i Biblo-appen, og prøv igen");
    CHECK(trError("reader_setup", "The Biblo reader connection isn't configured") ==
          "Forbindelsen til Biblos læser er ikke sat op.");
    CHECK(trError("no_such_code", "Library said no") == "Library said no");
    CHECK(trError("no_such_code", "") == "Noget gik galt.");
    CHECK(tr("Not in the table") == "Not in the table");
    language("en");
}

// Delivers what workers have posted to the main loop, until `done`.
static void pump(const std::function<bool()>& done) {
    for (int i = 0; i < 2000 && !done(); ++i) {
        while (g_main_context_iteration(nullptr, FALSE)) {}
        g_usleep(1000);
    }
}

TEST_CASE("async: results reach the main loop, exceptions become errors") {
    language("en");
    int value = 0;
    std::string err = "unset";
    async<int>([](std::string&) { return 42; }, [&](int v, std::string e) { value = v; err = e; });
    pump([&]() { return value != 0; });
    CHECK(value == 42);
    CHECK(err.empty());

    bool got = false;
    async<int>([](std::string&) -> int { throw std::runtime_error("boom"); },
               [&](int v, std::string e) { got = true; value = v; err = e; });
    pump([&]() { return got; });
    CHECK(got);
    CHECK(value == 0);
    CHECK(err == "Something went wrong.");
    pump([]() { return bg::pending == 0; });
    CHECK(bg::pending == 0);
}

TEST_CASE("Slot: only the newest load's answer is taken") {
    Slot slot;
    unsigned first = slot.start();
    unsigned second = slot.start();
    CHECK(slot.loading);
    CHECK_FALSE(slot.finish(first, "late"));
    CHECK(slot.loading);
    CHECK(slot.err.empty());
    CHECK(slot.finish(second, "err"));
    CHECK_FALSE(slot.loading);
    CHECK(slot.err == "err");
    unsigned third = slot.start();
    slot.cancel();
    CHECK_FALSE(slot.finish(third, "x"));
    CHECK_FALSE(slot.loading);
    CHECK(slot.err.empty());

    // Two titles opened in turn, answers arriving in reverse: the first's is dropped.
    std::string shown;
    Slot title;
    std::vector<std::pair<unsigned, std::string>> answers;
    answers.push_back({title.start(), "title 1"});
    answers.push_back({title.start(), "title 2"});
    for (auto it = answers.rbegin(); it != answers.rend(); ++it)
        if (title.finish(it->first, "")) shown = it->second;
    CHECK(shown == "title 2");
}

TEST_CASE("filterLibraries: name or town, any case, æøå either way") {
    std::vector<Library> all = {
        {"1", "Aarhus Kommunes Biblioteker", "Aarhus C"}, {"2", "Københavns Biblioteker", "København K"},
        {"3", "Rødovre Bibliotek", "Rødovre"},           {"4", "Odense Bibliotekerne", "Odense C"},
        {"5", "Syddjurs Bibliotek", "Rønde"},            {"6", "Ærø Folkebibliotek", "Ærøskøbing"},
        {"7", "Rebild Bibliotekerne", "Støvring"},
    };
    auto ids = [&](const std::string& q) {
        std::string out;
        for (const auto& l : filterLibraries(all, q)) out += l.id;
        return out;
    };
    CHECK(ids("") == "1234567");
    CHECK(ids("   ") == "1234567");
    CHECK(ids("ode") == "4");
    CHECK(ids("ODE") == "4");
    CHECK(ids("århus") == "1");
    CHECK(ids("aarhus") == "1");
    CHECK(ids("kobenhavn") == "2");
    CHECK(ids("koebenhavn") == "2");
    CHECK(ids("KØBEN") == "2");
    CHECK(ids("rodovre") == "3");
    CHECK(ids("aero") == "6");
    CHECK(ids("ronde") == "5");      // by town
    CHECK(ids("stovring") == "7");
    CHECK(ids("bib kom") == "1");    // every word must match
    CHECK(ids("xyz") == "");
    // A match at the start of a name word ranks above one inside a word.
    CHECK(ids("bibliotekerne") == "47");
    all.push_back({"8", "Det Lille Bibliotek", "Rødby"});
    CHECK(ids("rød").substr(0, 1) == "3");

    Core core(g_tmp + "/libs", "all", KINDLE_MOCK_DIR, "");
    std::string err;
    auto libs = core.libraries(err);
    CHECK(err.empty());
    CHECK(libs.size() > 90);
    auto hits = filterLibraries(libs, "ode");
    REQUIRE(!hits.empty());
    CHECK(hits[0].name.rfind("Odense", 0) == 0);
}

TEST_CASE("download helpers") {
    language("en");
    CHECK(progressFraction(0, 100) == 0.0);
    CHECK(progressFraction(60, 100) == doctest::Approx(0.6));
    CHECK(progressFraction(150, 100) == 1.0);
    CHECK(progressFraction(10, -1) == -1.0);
    CHECK(progressFraction(10, 0) == -1.0);
    CHECK(percentText(0.6) == "60%");
    CHECK(percentText(1.0) == "100%");
    CHECK(percentText(-1) == "");
    CHECK(formatSize(1227) == "2 KB");
    CHECK(formatSize(1) == "1 KB");
    CHECK(formatSize(840000) == "840 KB");
    CHECK(formatSize(1234567) == "1.2 MB");
    CHECK(kindName("sample") == "Sample");
    CHECK(kindName("something-else") == "something-else");
    language("da");
    CHECK(percentText(0.6) == "60 %");
    CHECK(formatSize(1234567) == "1,2 MB");
    CHECK(kindName("sample") == "Prøve");
    language("en");

    CHECK(downloadKey("sample", "w1") != downloadKey("other", "w1"));
    auto list = toDownloads(json::array({
        {{"kind", "sample"}, {"id", "w1"}, {"title", "1984"}, {"creator", "George Orwell"}, {"path", "/s/a.epub"},
         {"size", 1227}, {"savedAt", 5}},
        {{"kind", "other"}, {"id", "w2"}, {"path", "/s/b.bin"}},
        {{"kind", "sample"}, {"title", "no path"}},
        "junk",
    }));
    REQUIRE(list.size() == 2);
    CHECK(list[0].title == "1984");
    CHECK(list[0].size == 1227);
    CHECK(list[1].kind == "other");
    CHECK(toDownloads(json::object()).empty());

    // Copies in the documents folder: a sample's two names; another kind none yet.
    auto copies = documentCopies(list[0], "/docs");
    CHECK(copies == std::vector<std::string>{"/docs/Sample - 1984.azw3", "/docs/Sample - 1984.epub"});
    CHECK(documentCopies(list[1], "/docs").empty());

    ProgressThrottle t(0.1, 250);
    CHECK(t.due(0, 100, 0));          // the first
    CHECK(!t.due(5, 100, 1000));      // too small a step
    CHECK(!t.due(20, 100, 100));      // too soon
    CHECK(t.due(20, 100, 300));
    CHECK(t.due(100, 100, 301));      // the last, always
    ProgressThrottle u(0.1, 250);
    CHECK(u.due(1, -1, 0));
    CHECK(!u.due(2, -1, 100));
    CHECK(u.due(3, -1, 400));         // size unknown: by time only
}

TEST_CASE("samples: download with progress, list, cancel, remove with the copies") {
    language("en");
    unsetenv("BIBLO_DOCUMENTS");
    Core core(g_tmp + "/dl", "all", KINDLE_MOCK_DIR, "746100");
    std::string docs = documentsDir(core.dataDir());
    CHECK(docs == g_tmp + "/dl/documents");
    std::string err, code;
    int total = 0;
    auto hits = core.search("orwell", 0, total, err);
    REQUIRE(!hits.empty());
    const Book& b = hits[0];

    CHECK(downloadOnDisk(core, "sample", b.id, docs).phase == DownloadState::Idle);
    // Cancelled from the progress callback: nothing saved.
    auto none = saveSample(core, b.id, b.title, docs, "", [](int64_t, int64_t) { return false; }, err, code);
    CHECK(code == "cancelled");
    CHECK(!err.empty());
    CHECK(none.copy.empty());
    CHECK(listDownloads(core, err).empty());

    err.clear();
    code.clear();
    std::vector<std::pair<int64_t, int64_t>> steps;
    auto saved = saveSample(core, b.id, b.title, docs, "", [&](int64_t d, int64_t t) {
        steps.push_back({d, t});
        return true;
    }, err, code);
    CHECK(err.empty());
    REQUIRE(steps.size() == 8);
    CHECK(steps.back().first == steps.back().second);
    CHECK(fs::exists(saved.file.path));
    CHECK(fs::exists(saved.copy));
    CHECK(saved.copy.rfind(docs + "/Sample - ", 0) == 0);

    auto list = listDownloads(core, err);
    REQUIRE(list.size() == 1);
    CHECK(list[0].kind == "sample");
    CHECK(list[0].id == b.id);
    CHECK(list[0].path == saved.file.path);
    CHECK(list[0].size > 0);

    DownloadState st = downloadOnDisk(core, "sample", b.id, docs);
    CHECK(st.phase == DownloadState::Done);
    CHECK(st.copy == saved.copy);
    CHECK(downloadOnDisk(core, "other", b.id, docs).phase == DownloadState::Idle);

    // The copy gone from the documents folder: not "done" any more.
    fs::rename(saved.copy, saved.copy + ".bak");
    CHECK(downloadOnDisk(core, "sample", b.id, docs).phase == DownloadState::Idle);
    fs::rename(saved.copy + ".bak", saved.copy);

    CHECK(removeDownload(core, list[0], docs, err));
    CHECK(err.empty());
    CHECK(!fs::exists(saved.file.path));
    CHECK(!fs::exists(saved.copy));
    CHECK(listDownloads(core, err).empty());
    CHECK(downloadOnDisk(core, "sample", b.id, docs).phase == DownloadState::Idle);
    // Removing again is fine: it is gone either way.
    CHECK(removeDownload(core, list[0], docs, err));
}

TEST_CASE("reading defaults are device-wide and store only typography") {
    const auto dataDir = g_tmp + "/reader-settings";
    const auto defaults = ReaderSettings{}.toJson();
    CHECK(ReaderSettings::load(dataDir).toJson() == defaults);
    const json selected{{"font", "sans"}, {"textSize", 130}, {"margins", "wide"},
                        {"lineSpacing", "compact"}, {"alignment", "justify"}};
    const auto preferences = ReaderSettings::fromJson(selected);
    REQUIRE(preferences);
    REQUIRE(preferences->save(dataDir));
    CHECK(ReaderSettings::load(dataDir).toJson() == selected);

    auto invalid = selected;
    invalid["position"] = "epubcfi(/6/2)";
    CHECK_FALSE(ReaderSettings::fromJson(invalid));
    invalid = selected;
    invalid["font"] = "http://example.invalid";
    CHECK_FALSE(ReaderSettings::fromJson(invalid));
    invalid = selected;
    invalid["textSize"] = 181;
    CHECK_FALSE(ReaderSettings::fromJson(invalid));
    invalid.erase("alignment");
    CHECK_FALSE(ReaderSettings::fromJson(invalid));

    REQUIRE(g_file_set_contents((dataDir + "/reading-settings.json").c_str(), "{", -1, nullptr));
    CHECK(ReaderSettings::load(dataDir).toJson() == defaults);
}
