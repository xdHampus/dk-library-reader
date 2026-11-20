// The screenshot driver: --shot DIR --steps a,b,c runs each step, waits for
// the work it started, and saves DIR/<n>-<step>.png. Offline only.
#include <filesystem>
#include <sstream>

#include "app.h"
#include "i18n.h"
#include "screens.h"

struct Shot { std::string dir; std::vector<std::string> steps; size_t i = 0; int quiet = 0; bool started = false; };
static Shot SHOT;

// One screenshot step; kindle/README.md lists them all. For example:
//   home | search=<q> | loans | reservations | account | login | libraries
//   page=<n>            go to page n of the current list
//   shelf=<n>           "See all" of the n-th front-page shelf
//   title=<id|loanN|resultN|shelfN:M>
//   signin | shared     sign in with one or two demo cards (offline only)
//   borrow | reserve | return | favorite   on the open title
//   related=<n>         open the n-th related list of the open title
//   sample[=<percent>]  get the open title's sample, or show it stopped at <percent>
//   wait                take another shot without doing anything
static void runStep(const std::string& st) {
    auto eq = st.find('=');
    std::string k = st.substr(0, eq), v = eq == std::string::npos ? "" : st.substr(eq + 1);
    if (k == "home") { A.back.clear(); go(Screen::Home); }
    else if (k == "loans") { A.back.clear(); A.showReservations = false; go(Screen::Loans); }
    else if (k == "reservations") { A.back.clear(); A.showReservations = true; go(Screen::Loans); }
    else if (k == "account") { A.back.clear(); go(Screen::Account); }
    else if (k == "login") { A.back.clear(); go(Screen::Login); }
    else if (k == "libraries") {  // libraries=<text>: with that typed in the filter
        A.back = {Screen::Login};
        go(Screen::Libraries);
        gtk_entry_set_text(GTK_ENTRY(A.libraryEntry), v.c_str());
    }
    else if (k == "signin" || k == "shared") {  // shared: a household of two, the first active
        // The demo cards exist only in the offline fixtures; main() already
        // refuses steps otherwise, this keeps them from ever reaching a library.
        if (A.core->mockMode() != "all") { g_printerr("%s: needs BIBLO_MOCK=all\n", k.c_str()); return; }
        bool two = k == "shared";
        async<Session>([two](std::string& e) {
            A.core->login("0101231234", "1234", e);
            if (two) {
                A.core->login("1503085678", "1234", e);
                A.core->login("0101231234", "1234", e);  // the same card again switches back
            }
            return readSession();
        }, [](Session s, std::string e) {
            if (!e.empty()) g_printerr("signin: %s\n", e.c_str());
            applySession(s);
            redraw();
        });
    }
    else if (k == "search") { A.back.clear(); go(Screen::Search); gtk_entry_set_text(GTK_ENTRY(A.searchEntry), v.c_str()); runSearch(v); }
    else if (k == "always" || k == "categories") { A.back.clear(); A.homeSection = k; A.page = 0; go(Screen::Home); }
    else if (k == "category") {  // the n-th category
        size_t n = v.empty() ? 1 : std::stoul(v);
        if (n >= 1 && n <= A.categories.size()) openCategory(A.categories[n - 1].first, A.categories[n - 1].second);
    }
    else if (k == "type") { A.back.clear(); go(Screen::Search); gtk_entry_set_text(GTK_ENTRY(A.searchEntry), v.c_str()); }
    else if (k == "suggestion") {  // tap the n-th suggestion
        size_t n = std::stoul(v);
        if (n >= 1 && n <= A.suggestions.size()) runSearch(A.suggestions[n - 1].query, A.suggestions[n - 1].type);
    }
    else if (k == "page") { A.page = std::stoi(v) - 1; redraw(); }
    else if (k == "shelf") {
        size_t n = std::stoul(v);
        A.back = {Screen::Home};
        if (n >= 1 && n <= A.shelves.size()) { A.shelf = A.shelves[n - 1]; A.shelfSlot.cancel(); go(Screen::Shelf); }
    }
    else if (k == "title") {
        Book b;
        A.back = {Screen::Home};
        if (v.rfind("loan", 0) == 0) { A.back = {Screen::Loans}; size_t n = std::stoul(v.substr(4)); if (n >= 1 && n <= A.loans.size()) b = A.loans[n - 1]; }
        else if (v.rfind("result", 0) == 0) { A.back = {Screen::Search}; size_t n = std::stoul(v.substr(6)); if (n >= 1 && n <= A.results.size()) b = A.results[n - 1]; }
        else if (v.rfind("shelf", 0) == 0) {
            size_t c = v.find(':');
            size_t sh = std::stoul(v.substr(5, c - 5)), it = std::stoul(v.substr(c + 1));
            if (sh >= 1 && sh <= A.shelves.size() && it >= 1 && it <= A.shelves[sh - 1].items.size()) b = A.shelves[sh - 1].items[it - 1];
        }
        else b.id = v;
        A.title = b;
        A.titleLoaded = false;
        go(Screen::Title);
    }
    else if (k == "borrow") doBorrow();
    else if (k == "libby") showOnline(A.title);
    else if (k == "reserve") doReserve();
    else if (k == "favorite") doFavorite();
    else if (k == "lang") { i18n::setChoice(v.empty() ? "auto" : v); redraw(); }
    else if (k == "searchhome") { A.back.clear(); A.query.clear(); A.results.clear(); A.searchSlot.cancel(); go(Screen::Search); }
    else if (k == "howloans") showHowLoansWork();
    else if (k == "messages") { A.back = {Screen::Account}; go(Screen::Messages); }
    else if (k == "message") {
        size_t n = std::stoul(v);
        if (n >= 1 && n <= A.messages.size()) { A.message = A.messages[n - 1]; A.back = {Screen::Account, Screen::Messages}; go(Screen::Message); }
    }
    else if (k == "settings") { A.back = {Screen::Account}; go(Screen::Settings); }
    else if (k == "editcontact") { A.back = {Screen::Account}; editContact(v.empty() ? "email" : v); }
    else if (k == "changepin") { A.back = {Screen::Account, Screen::Settings}; go(Screen::ChangePin); }
    else if (k == "help") { A.back = {Screen::Account, Screen::Settings}; go(Screen::Help); }
    else if (k == "changelibrary") confirmChangeLibrary();
    else if (k == "editions") openEditions();
    else if (k == "sample") {  // sample=<percent>: shows the download stopped there, without downloading
        if (v.empty()) getSample(A.title);
        else freezeDownload("sample", A.title.id, v == "?" ? -1 : std::stoi(v) / 100.0);
    }
    else if (k == "removesample") {  // tap the trash beside a downloaded sample
        auto it = A.downloads.find(downloadKey("sample", A.title.id));
        if (it != A.downloads.end() && it->second.phase == DownloadState::Done) confirmRemove(it->second.file);
    }
    else if (k == "panel") {  // tap the n-th button of the open panel
        size_t n = std::stoul(v.empty() ? "1" : v);
        if (A.panel.open && n >= 1 && n <= A.panel.actions.size()) {
            auto fn = A.panel.actions[n - 1].second;
            A.panel.open = false;
            if (fn) fn();
            redraw();
        }
    }
    else if (k == "downloads") { A.back = {Screen::Account, Screen::Settings}; go(Screen::Downloads); }
    else if (k == "more") openTitleMore();
    else if (k == "filters") { A.back = {Screen::Search}; go(Screen::Filters); }
    else if (k == "ebooks") { A.ebooksOnly = v != "off"; savePrefs(); if (!A.query.empty()) runSearch(A.query); }
    else if (k == "renew") doRenew({A.title});
    else if (k == "renewall") { std::vector<Book> r; for (auto& b : A.loans) if (b.renewable) r.push_back(b); doRenew(r); }
    else if (k == "convert") {
        size_t n = std::stoul(v.empty() ? "1" : v);
        std::vector<Book> ready;
        for (auto& b : A.reservations) if (b.status == "ready") ready.push_back(b);
        if (n >= 1 && n <= ready.size()) doConvert(ready[n - 1]);
    }
    else if (k == "related") {
        size_t n = std::stoul(v);
        std::vector<Related> rel = shownRelated(A.title);
        if (n >= 1 && n <= rel.size()) openRelated(rel[n - 1]);
    }
    else if (k == "wait") {}
    else g_printerr("unknown step: %s\n", st.c_str());
}

static std::string stepFile(std::string st) {
    for (auto& c : st) if (!isalnum((unsigned char)c) && c != '-') c = '_';
    return st.substr(0, 40);
}

// A step that throws (a bad number, say) is reported, not fatal.
static void runStepSafely(const std::string& st) {
    try {
        runStep(st);
    } catch (const std::exception& e) {
        g_printerr("step %s failed: %s\n", st.c_str(), e.what());
    }
}

static gboolean shotTick(gpointer) {
    if (!SHOT.started) {
        SHOT.started = true;
        runStepSafely(SHOT.steps[0]);
        return TRUE;
    }
    if (bg::pending > 0) { SHOT.quiet = 0; return TRUE; }
    if (++SHOT.quiet < 4) return TRUE;  // let covers and the redraw settle
    while (gtk_events_pending()) gtk_main_iteration();
    GdkWindow* win = A.window->window;
    GdkPixbuf* pb = gdk_pixbuf_get_from_drawable(nullptr, win, nullptr, 0, 0, 0, 0, A.W, A.H);
    std::string path = SHOT.dir + "/" + std::to_string(SHOT.i + 1) + "-" + stepFile(SHOT.steps[SHOT.i]) + ".png";
    gdk_pixbuf_saturate_and_pixelate(pb, pb, 0.0, FALSE);
    gdk_pixbuf_save(pb, path.c_str(), "png", nullptr, nullptr);
    g_object_unref(pb);
    g_print("shot %s\n", path.c_str());
    if (++SHOT.i >= SHOT.steps.size()) { gtk_main_quit(); return FALSE; }
    SHOT.quiet = 0;
    runStepSafely(SHOT.steps[SHOT.i]);
    return TRUE;
}

bool previewArgs(int argc, char** argv, int& i) {
    std::string a = argv[i];
    if (a == "--shot" && i + 1 < argc) { SHOT.dir = argv[++i]; return true; }
    if (a == "--steps" && i + 1 < argc) {
        std::stringstream ss(argv[++i]);
        std::string st;
        while (std::getline(ss, st, ',')) SHOT.steps.push_back(st);
        return true;
    }
    return false;
}

bool previewWanted() { return !SHOT.dir.empty() && !SHOT.steps.empty(); }

void startPreview() {
    std::error_code ec;
    std::filesystem::create_directories(SHOT.dir, ec);
    g_timeout_add(250, shotTick, nullptr);
}
