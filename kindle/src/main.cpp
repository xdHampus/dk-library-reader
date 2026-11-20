// Biblo for Kindle: the native GTK2 app.
//
// The whole screen is drawn with cairo/pango into one drawing area, the way the
// Kindle's own pages look: white, black type, hairline rules, paged (never
// scrolled) lists and a bottom tab bar. Real GtkEntry widgets are laid over the
// drawing only where text is typed, so on the device the system keyboard opens.
//
// Same binary on the desktop: run it at Kindle resolution under Xvfb to preview.
//   --size WxH         window size (default 1236x1648, Paperwhite 5)
//   --shot DIR         run --steps, save DIR/<n>-<step>.png after each, then exit
//   --steps a,b,c      see preview.cpp for the vocabulary; needs BIBLO_MOCK=all
//
// Environment: BIBLO_DATA (state dir), BIBLO_MOCK (live by default; "account"
// for demo patrons over the live catalogue, "all" fully offline),
// BIBLO_MOCK_DIR (fixtures), BIBLO_AGENCY (library id), BIBLO_LANG (da|en;
// otherwise Settings, then the Kindle's locale).
//
// Network work runs through async() (see async.h for its rules); the main
// thread draws from what App holds and never calls Core.
//
// This file: navigation, the session cache and the GTK plumbing. The screens
// are in screen_*.cpp, drawing helpers in draw.cpp, rows.cpp and covers.cpp.
#include <gtk/gtk.h>
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <sstream>

#include "app.h"
#include "async.h"
#include "core.h"
#include "draw.h"
#include "i18n.h"
#include "screens.h"

namespace fs = std::filesystem;

App A;

void redraw() { gtk_widget_queue_draw(A.area); }

Session readSession() {
    Session s;
    s.signedIn = A.core->loggedIn();
    s.agency = A.core->agencyId();
    s.people = A.core->people();
    return s;
}

void applySession(const Session& s) {
    A.signedIn = s.signedIn;
    A.agency = s.agency;
    A.people = s.people;
}

bool shared() { return A.people.size() > 1; }

void showPanel(const std::string& title, const std::string& body,
               std::vector<std::pair<std::string, std::function<void()>>> actions) {
    A.panel.open = true;
    A.panel.title = title;
    A.panel.body = body;
    A.panel.qr.clear();
    A.panel.actions = std::move(actions);
    redraw();
}

// ---------------------------------------------------------------- navigation

static void hideEntries() {
    gtk_widget_hide(A.searchEntry);
    gtk_widget_hide(A.cardEntry);
    gtk_widget_hide(A.pinEntry);
    for (GtkWidget* w : {A.editEntry, A.pinOldEntry, A.pinNewEntry, A.pinNew2Entry, A.libraryEntry}) gtk_widget_hide(w);
}

void go(Screen s) {
    // Browsing works signed out (the API allows it); loans and account need a card.
    bool needsCard = s == Screen::Loans || s == Screen::Account || s == Screen::Messages || s == Screen::Settings ||
                     s == Screen::EditContact || s == Screen::ChangePin || s == Screen::Downloads;
    if (needsCard && !A.signedIn) s = Screen::Login;
    A.screen = s;
    A.page = 0;
    A.status.clear();
    A.chooser.open = false;
    A.panel.open = false;
    hideEntries();
    switch (s) {
    case Screen::Login:
        gtk_widget_show(A.cardEntry);
        gtk_widget_show(A.pinEntry);
        break;
    case Screen::Libraries:
        gtk_entry_set_text(GTK_ENTRY(A.libraryEntry), "");
        gtk_widget_show(A.libraryEntry);
        enterLibraries();
        break;
    case Screen::Search:
        gtk_widget_show(A.searchEntry);
        gtk_widget_grab_focus(A.searchEntry);
        enterSearch();
        break;
    case Screen::Filters: enterFilters(); break;
    case Screen::Messages: enterMessages(); break;
    case Screen::Message: enterMessage(); break;
    case Screen::Editions: break;
    case Screen::Settings:
        if (!A.accountLoaded) loadAccount();
        break;
    case Screen::EditContact:
        gtk_widget_show(A.editEntry);
        gtk_widget_grab_focus(A.editEntry);
        break;
    case Screen::ChangePin:
        for (GtkWidget* w : {A.pinOldEntry, A.pinNewEntry, A.pinNew2Entry}) gtk_widget_show(w);
        gtk_widget_grab_focus(A.pinOldEntry);
        break;
    case Screen::Help: enterHelp(); break;
    case Screen::Home: loadHomeSection(); break;
    case Screen::Category: enterCategory(); break;
    case Screen::Shelf: break;
    case Screen::Loans: loadLoans(); break;
    case Screen::Title: enterTitle(); break;
    case Screen::TitleMore: break;
    case Screen::Downloads: enterDownloads(); break;
    case Screen::Account: loadAccount(); break;
    }
    redraw();
}

void open(Screen s) {
    A.back.push_back(A.screen);
    go(s);
}

void goBack() {
    Screen prev = A.back.empty() ? Screen::Home : A.back.back();
    if (!A.back.empty()) A.back.pop_back();
    go(prev);
}

// ---------------------------------------------------------------- GTK plumbing

static gboolean onExpose(GtkWidget* w, GdkEventExpose*, gpointer) {
    cairo_t* cr = gdk_cairo_create(w->window);
    A.W = w->allocation.width;
    A.H = w->allocation.height;
    A.s = A.W / 1236.0;
    cairo_set_source_rgb(cr, 1, 1, 1);  // pure white
    cairo_paint(cr);
    A.hits.clear();
    switch (A.screen) {
    case Screen::Login: drawLogin(cr); break;
    case Screen::Libraries: drawLibraries(cr); break;
    case Screen::Home: drawHome(cr); break;
    case Screen::Shelf: drawShelf(cr); break;
    case Screen::Category: drawCategory(cr); break;
    case Screen::Search: drawSearch(cr); break;
    case Screen::Loans: drawLoans(cr); break;
    case Screen::Title: drawTitle(cr); break;
    case Screen::Account: drawAccount(cr); break;
    case Screen::Messages: drawMessages(cr); break;
    case Screen::Message: drawMessage(cr); break;
    case Screen::Editions: drawEditions(cr); break;
    case Screen::Filters: drawFilters(cr); break;
    case Screen::Settings: drawSettings(cr); break;
    case Screen::EditContact: drawEditContact(cr); break;
    case Screen::ChangePin: drawChangePin(cr); break;
    case Screen::Help: drawHelp(cr); break;
    case Screen::TitleMore: drawTitleMore(cr); break;
    case Screen::Downloads: drawDownloads(cr); break;
    }
    if (A.screen != Screen::Login && A.screen != Screen::Libraries) bottomNav(cr);
    if (A.chooser.open && A.screen == Screen::Title) drawChooser(cr);
    if (A.panel.open) drawPanel(cr);
    cairo_destroy(cr);
    return TRUE;
}

static gboolean onPress(GtkWidget*, GdkEventButton* e, gpointer) {
    for (auto it = A.hits.rbegin(); it != A.hits.rend(); ++it) {
        if (e->x >= it->x && e->x < it->x + it->w && e->y >= it->y && e->y < it->y + it->h) {
            auto fn = it->fn;  // go() rebuilds hits
            fn();
            return TRUE;
        }
    }
    return FALSE;
}

static GtkWidget* makeEntry(bool secret) {
    GtkWidget* e = gtk_entry_new();
    gtk_entry_set_has_frame(GTK_ENTRY(e), FALSE);
    gtk_entry_set_visibility(GTK_ENTRY(e), !secret);
    std::ostringstream fd;
    fd << FONT << " " << (int)std::lround(px(TEXT_L)) << "px";
    PangoFontDescription* d = pango_font_description_from_string(fd.str().c_str());
    gtk_widget_modify_font(e, d);
    pango_font_description_free(d);
    GdkColor white = {0, 0xffff, 0xffff, 0xffff};
    gtk_widget_modify_base(e, GTK_STATE_NORMAL, &white);
    gtk_fixed_put(GTK_FIXED(A.fixed), e, 0, 0);
    return e;
}

// Fixtures: $BIBLO_MOCK_DIR, else <exe>/../share/biblo/mock (installed), else
// the source tree's lib/mock (a build in kindle/build).
static std::string defaultMockDir() {
    if (const char* d = getenv("BIBLO_MOCK_DIR")) return d;
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n > 0) {
        buf[n] = 0;
        fs::path exe = fs::path(buf).parent_path();
        std::error_code ec;
        for (auto p : {exe / "../share/biblo/mock", exe / "../../lib/mock"})
            if (fs::exists(p / "account.json", ec)) return fs::canonical(p, ec).string();
    }
    return "";
}

int main(int argc, char** argv) {
    gtk_init(&argc, &argv);
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--size" && i + 1 < argc) sscanf(argv[++i], "%dx%d", &A.W, &A.H);
        else previewArgs(argc, argv, i);
    }
    A.s = A.W / 1236.0;

    const char* dd = getenv("BIBLO_DATA");
    const char* home = getenv("HOME");
    std::string dataDir = dd ? dd : std::string(home ? home : ".") + "/.local/share/biblo-kindle";
    // Live by default. BIBLO_MOCK=account gives demo patrons over the live
    // catalogue, =all is fully offline; "live" or empty means live.
    std::string mock = getenv("BIBLO_MOCK") ? getenv("BIBLO_MOCK") : "";
    if (mock == "live") mock.clear();
    // The steps sign in with demo cards and borrow; never against a library.
    if (previewWanted() && mock != "all") {
        g_printerr("--steps runs only with BIBLO_MOCK=all\n");
        return 2;
    }
    const char* agency = getenv("BIBLO_AGENCY");
    static Core core(dataDir, mock, defaultMockDir(), agency ? agency : "");
    A.core = &core;
    i18n::init(dataDir);

    A.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    // Kindle window manager protocol: application layer, named, with the status bar.
    gtk_window_set_title(GTK_WINDOW(A.window), "L:A_N:application_PC:T_ID:io.github.xdhampus.biblo");
    gtk_window_set_default_size(GTK_WINDOW(A.window), A.W, A.H);
    gtk_window_set_resizable(GTK_WINDOW(A.window), FALSE);
    g_signal_connect(A.window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    A.fixed = gtk_fixed_new();
    gtk_container_add(GTK_CONTAINER(A.window), A.fixed);
    A.area = gtk_drawing_area_new();
    gtk_widget_set_size_request(A.area, A.W, A.H);
    gtk_widget_add_events(A.area, GDK_BUTTON_PRESS_MASK);
    g_signal_connect(A.area, "expose-event", G_CALLBACK(onExpose), nullptr);
    g_signal_connect(A.area, "button-press-event", G_CALLBACK(onPress), nullptr);
    gtk_fixed_put(GTK_FIXED(A.fixed), A.area, 0, 0);

    A.searchEntry = makeEntry(false);
    g_signal_connect(A.searchEntry, "activate", G_CALLBACK(+[](GtkEntry* e, gpointer) {
        std::string q = gtk_entry_get_text(e);
        if (!q.empty()) runSearch(q);
    }), nullptr);
    g_signal_connect(A.searchEntry, "changed", G_CALLBACK(onSearchTyped), nullptr);
    A.cardEntry = makeEntry(false);
    A.pinEntry = makeEntry(true);
    g_signal_connect(A.pinEntry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer) { doLogin(); }), nullptr);
    A.editEntry = makeEntry(false);
    g_signal_connect(A.editEntry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer) { saveContact(); }), nullptr);
    A.pinOldEntry = makeEntry(true);
    A.pinNewEntry = makeEntry(true);
    A.pinNew2Entry = makeEntry(true);
    g_signal_connect(A.pinNew2Entry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer) { savePin(); }), nullptr);
    A.libraryEntry = makeEntry(false);
    g_signal_connect(A.libraryEntry, "changed", G_CALLBACK(onLibraryTyped), nullptr);

    gtk_widget_show_all(A.window);
    // Read once before the main loop runs (nothing waits on it yet); from
    // here on the session is refreshed by workers.
    applySession(readSession());
    loadPrefs();
    // The library's name for the sign-in screen.
    if (!A.agency.empty()) {
        std::string id = A.agency;
        async<std::string>([id](std::string& e) {
            for (auto& l : A.core->libraries(e)) if (l.id == id) return l.name;
            return std::string();
        }, [](std::string name, std::string) { if (!name.empty()) A.libraryName = name; redraw(); });
    }
    go(A.agency.empty() ? Screen::Login : Screen::Home);
    if (previewWanted()) startPreview();
    gtk_main();
    // Workers may be inside Core; let them finish before it is destroyed.
    bg::shutdown();
    return 0;
}
