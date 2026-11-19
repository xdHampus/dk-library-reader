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
//   --steps a,b,c      see runStep() for the vocabulary
//
// Environment: BIBLO_DATA (state dir), BIBLO_MOCK ("account" default, "all",
// or "" for live), BIBLO_MOCK_DIR (fixtures), BIBLO_AGENCY (library id),
// BIBLO_LANG (da|en; otherwise Settings, then the Kindle's locale).
#include "core.h"
#include "i18n.h"
#include "reader_view.h"

#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

// ---------------------------------------------------------------- async

static std::atomic<int> g_pending{0};

// Run work() on a thread, then done() on the GTK main loop.
template <typename T>
static void async(std::function<T()> work, std::function<void(T)> done) {
    ++g_pending;
    std::thread([work, done]() {
        auto result = std::make_shared<T>(work());
        auto* cb = new std::function<void()>([done, result]() { done(*result); });
        g_idle_add([](gpointer p) -> gboolean {
            auto* f = static_cast<std::function<void()>*>(p);
            (*f)();
            delete f;
            --g_pending;
            return FALSE;
        }, cb);
    }).detach();
}

// ---------------------------------------------------------------- app state

enum class Screen { Login, Libraries, Home, Shelf, Search, Loans, Title, Account,
                    Messages, Message, Editions, Filters, Settings, EditContact, ChangePin, Help, Category };

struct App {
    Core* core = nullptr;
    bool offlineLoanAvailable = false;
    GtkWidget* window = nullptr;
    GtkWidget* fixed = nullptr;
    GtkWidget* area = nullptr;
    GtkWidget* searchEntry = nullptr;
    GtkWidget* cardEntry = nullptr;
    GtkWidget* pinEntry = nullptr;
    int W = 1236, H = 1648;
    double s = 1.0;  // scale against the 1236 px Paperwhite 5 layout

    Screen screen = Screen::Home;
    std::vector<Screen> back;   // where the back arrow returns to
    int page = 0;
    std::string status;         // one-line message
    bool loading = false;

    std::vector<Shelf> shelves;
    // Home tabs: "discover" (the front page), "always", "categories".
    std::string homeSection = "discover";
    std::vector<Shelf> alwaysShelves;
    std::vector<std::pair<std::string, std::string>> categories;
    bool homeLoaded[3] = {false, false, false};
    std::string categoryId, categoryTitle;
    std::vector<Shelf> categoryShelves;
    bool categoryLoaded = false;
    Shelf shelf;                // "See all" of one shelf, or a related list
    std::vector<Book> loans, reservations;
    bool loansLoaded = false;
    bool showReservations = false;
    std::vector<Book> results;
    int resultsTotal = 0;
    std::string query;
    std::string queryType;                 // "" or the type a suggestion chose (creator, subject, title)
    std::vector<Suggestion> suggestions;   // while typing; shown instead of results
    guint suggestTimer = 0;
    Book title;
    bool titleLoaded = false;
    AccountInfo account;
    bool accountLoaded = false;
    std::vector<Library> libraries;
    std::string libraryName;
    bool busy = false;          // a borrow / return / reserve in flight
    std::vector<Person> people; // everyone signed in on this device
    bool addingPerson = false;  // the sign-in screen adds a second person
    // "Borrow on whose card?" over the title page, on a shared device.
    struct Choice { Person person; std::string detail; };
    struct Chooser { bool open = false; bool reserve = false; std::vector<Choice> options; } chooser;
    // A panel over any screen: an explanation or a confirmation.
    struct Panel {
        bool open = false;
        std::string title, body;
        std::vector<std::pair<std::string, std::function<void()>>> actions;  // first = primary
    } panel;

    // Search: e-books only (on by default, remembered), facet filters, recent searches.
    bool ebooksOnly = true;
    biblo::json filters = biblo::json::object();
    biblo::json facets = biblo::json::array();
    bool facetsLoaded = false;
    std::vector<std::string> recent;
    // Messages from the library.
    std::vector<Message> messages;
    bool messagesLoaded = false;
    Message message;
    // Samples, by work id: "downloading" or "done".
    std::map<std::string, std::string> sampleState;
    // Settings forms.
    GtkWidget* editEntry = nullptr;
    GtkWidget* pinOldEntry = nullptr;
    GtkWidget* pinNewEntry = nullptr;
    GtkWidget* pinNew2Entry = nullptr;
    std::string editKind;       // "email" or "phone"
    bool editNotify = true;
    biblo::json help = biblo::json::object();

    std::map<std::string, GdkPixbuf*> covers;  // id -> grayscale pixbuf (original size)
    std::map<std::string, bool> coverRequested;

    struct Hit { double x, y, w, h; std::function<void()> fn; };
    std::vector<Hit> hits;
};

static App A;
static const char* FONT = "Amazon Ember,Inter,Noto Sans,DejaVu Sans";

static void redraw() { gtk_widget_queue_draw(A.area); }
static void go(Screen s);

static void loadPeople() { A.people = A.core->people(); }

static void showPanel(const std::string& title, const std::string& body,
                      std::vector<std::pair<std::string, std::function<void()>>> actions) {
    A.panel.open = true;
    A.panel.title = title;
    A.panel.body = body;
    A.panel.actions = std::move(actions);
    redraw();
}
static bool shared() { return A.people.size() > 1; }
static std::string firstName(const std::string& name) {
    auto sp = name.find(' ');
    return sp == std::string::npos ? name : name.substr(0, sp);
}

// ---------------------------------------------------------------- drawing helpers

static double px(double v) { return v * A.s; }

static PangoLayout* layout(cairo_t* cr, const std::string& text, double size, bool bold,
                           double width = -1, int maxLines = 1, bool center = false) {
    PangoLayout* l = pango_cairo_create_layout(cr);
    std::ostringstream fd;
    fd << FONT << (bold ? " Bold " : " ") << (int)std::lround(px(size)) << "px";
    PangoFontDescription* d = pango_font_description_from_string(fd.str().c_str());
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    pango_layout_set_text(l, text.c_str(), -1);
    if (width > 0) {
        pango_layout_set_width(l, (int)(width * PANGO_SCALE));
        pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
        pango_layout_set_height(l, -maxLines);
    }
    if (center) pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    return l;
}

// Draws text with its top-left at (x, y). Returns the height used.
static double text(cairo_t* cr, double x, double y, const std::string& t, double size, bool bold = false,
                   double gray = 0.0, double width = -1, int maxLines = 1, bool center = false) {
    PangoLayout* l = layout(cr, t, size, bold, width, maxLines, center);
    cairo_set_source_rgb(cr, gray, gray, gray);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return h;
}

static double textWidth(cairo_t* cr, const std::string& t, double size, bool bold) {
    PangoLayout* l = layout(cr, t, size, bold);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return w;
}

static void rule(cairo_t* cr, double x, double y, double w, double gray = 0.75) {
    cairo_set_source_rgb(cr, gray, gray, gray);
    cairo_rectangle(cr, x, y, w, std::max(1.0, px(2)));
    cairo_fill(cr);
}

static void roundRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void hit(double x, double y, double w, double h, std::function<void()> fn) {
    A.hits.push_back({x, y, w, h, std::move(fn)});
}

// Kindle-style button: filled black (primary) or 3px black outline, rounded.
static void button(cairo_t* cr, double x, double y, double w, double h, const std::string& label,
                   bool primary, std::function<void()> fn, bool enabled = true) {
    roundRect(cr, x, y, w, h, px(12));
    if (primary && enabled) {
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_fill(cr);
    } else {
        double g = enabled ? 0 : 0.6;
        cairo_set_source_rgb(cr, g, g, g);
        cairo_set_line_width(cr, px(3));
        cairo_stroke(cr);
    }
    PangoLayout* l = layout(cr, label, 34, true, w - px(20), 1, true);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    double g = primary && enabled ? 1.0 : (enabled ? 0.0 : 0.6);
    cairo_set_source_rgb(cr, g, g, g);
    cairo_move_to(cr, x + px(10), y + (h - lh) / 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    if (enabled && fn) hit(x, y, w, h, fn);
}

// A small rounded label, e.g. "Always available".
static double chip(cairo_t* cr, double x, double y, const std::string& label) {
    double w = textWidth(cr, label, 24, true) + px(28), h = px(44);
    roundRect(cr, x, y, w, h, px(22));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(2));
    cairo_stroke(cr);
    text(cr, x + px(14), y + px(8), label, 24, true);
    return w;
}

// ---------------------------------------------------------------- icons (stroked, 1em box)

enum class Icon { Home, Search, Book, Person, Back, Menu, Check, Prev, Next, Close, Calendar, Globe, Clock, People, Heart, HeartFilled };

static void icon(cairo_t* cr, Icon ic, double x, double y, double sz, bool heavy = false) {
    cairo_save(cr);
    cairo_new_path(cr);  // pango leaves a current point behind; don't join to it
    cairo_translate(cr, x, y);
    cairo_scale(cr, sz / 24.0, sz / 24.0);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, heavy ? 2.4 : 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    switch (ic) {
    case Icon::Home:
        cairo_move_to(cr, 3, 11); cairo_line_to(cr, 12, 3); cairo_line_to(cr, 21, 11);
        cairo_move_to(cr, 5.5, 9); cairo_line_to(cr, 5.5, 21); cairo_line_to(cr, 18.5, 21); cairo_line_to(cr, 18.5, 9);
        cairo_move_to(cr, 10, 21); cairo_line_to(cr, 10, 15); cairo_line_to(cr, 14, 15); cairo_line_to(cr, 14, 21);
        break;
    case Icon::Search:
        cairo_arc(cr, 10.5, 10.5, 6.5, 0, 2 * M_PI);
        cairo_move_to(cr, 15.5, 15.5); cairo_line_to(cr, 21, 21);
        break;
    case Icon::Book:
        cairo_move_to(cr, 12, 6); cairo_curve_to(cr, 9, 4, 5, 4, 2.5, 5); cairo_line_to(cr, 2.5, 19);
        cairo_curve_to(cr, 5, 18, 9, 18, 12, 20); cairo_curve_to(cr, 15, 18, 19, 18, 21.5, 19);
        cairo_line_to(cr, 21.5, 5); cairo_curve_to(cr, 19, 4, 15, 4, 12, 6); cairo_line_to(cr, 12, 20);
        break;
    case Icon::Person:
        cairo_arc(cr, 12, 8, 4, 0, 2 * M_PI);
        cairo_move_to(cr, 4, 21); cairo_curve_to(cr, 4, 15, 20, 15, 20, 21);
        break;
    case Icon::Back:
        cairo_move_to(cr, 15, 4); cairo_line_to(cr, 7, 12); cairo_line_to(cr, 15, 20);
        break;
    case Icon::Prev:
        cairo_move_to(cr, 15, 5); cairo_line_to(cr, 8, 12); cairo_line_to(cr, 15, 19);
        break;
    case Icon::Next:
        cairo_move_to(cr, 9, 5); cairo_line_to(cr, 16, 12); cairo_line_to(cr, 9, 19);
        break;
    case Icon::Menu:
        for (double cy : std::array<double, 3>{5.0, 12.0, 19.0}) { cairo_new_sub_path(cr); cairo_arc(cr, 12, cy, 1.6, 0, 2 * M_PI); }
        cairo_fill(cr);
        break;
    case Icon::Check:
        cairo_move_to(cr, 4, 12.5); cairo_line_to(cr, 9.5, 18); cairo_line_to(cr, 20, 6);
        break;
    case Icon::Close:
        cairo_move_to(cr, 5, 5); cairo_line_to(cr, 19, 19);
        cairo_move_to(cr, 19, 5); cairo_line_to(cr, 5, 19);
        break;
    case Icon::Calendar:
        cairo_rectangle(cr, 3.5, 5, 17, 15.5);
        cairo_move_to(cr, 3.5, 10); cairo_line_to(cr, 20.5, 10);
        cairo_move_to(cr, 8, 3); cairo_line_to(cr, 8, 7);
        cairo_move_to(cr, 16, 3); cairo_line_to(cr, 16, 7);
        break;
    case Icon::Globe:
        cairo_arc(cr, 12, 12, 9, 0, 2 * M_PI);
        cairo_move_to(cr, 3, 12); cairo_line_to(cr, 21, 12);
        cairo_move_to(cr, 12, 3); cairo_curve_to(cr, 7, 8, 7, 16, 12, 21);
        cairo_move_to(cr, 12, 3); cairo_curve_to(cr, 17, 8, 17, 16, 12, 21);
        break;
    case Icon::Clock:
        cairo_arc(cr, 12, 12, 9, 0, 2 * M_PI);
        cairo_move_to(cr, 12, 7); cairo_line_to(cr, 12, 12); cairo_line_to(cr, 15.5, 14);
        break;
    case Icon::People:
        cairo_arc(cr, 9, 8, 3.5, 0, 2 * M_PI);
        cairo_move_to(cr, 2.5, 20); cairo_curve_to(cr, 2.5, 14, 15.5, 14, 15.5, 20);
        cairo_new_sub_path(cr); cairo_arc(cr, 16.5, 7.5, 3, -M_PI / 2, M_PI / 2);
        cairo_move_to(cr, 18, 14.2); cairo_curve_to(cr, 20.5, 15, 21.5, 17, 21.5, 20);
        break;
    case Icon::Heart:
    case Icon::HeartFilled:
        cairo_move_to(cr, 12, 20.5);
        cairo_curve_to(cr, 2, 13.5, 2.5, 5, 8, 4.5);
        cairo_curve_to(cr, 10.2, 4.3, 11.4, 5.6, 12, 7);
        cairo_curve_to(cr, 12.6, 5.6, 13.8, 4.3, 16, 4.5);
        cairo_curve_to(cr, 21.5, 5, 22, 13.5, 12, 20.5);
        cairo_close_path(cr);
        if (ic == Icon::HeartFilled) cairo_fill_preserve(cr);
        break;
    }
    cairo_stroke(cr);
    cairo_restore(cr);
}

// ---------------------------------------------------------------- covers

static void requestCover(const Book& b) {
    if (b.coverUrl.empty() || A.coverRequested[b.id]) return;
    A.coverRequested[b.id] = true;
    Book copy = b;
    async<std::string>([copy]() { return A.core->coverPath(copy); }, [id = b.id](std::string path) {
        if (path.empty()) return;
        GError* e = nullptr;
        GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &e);
        if (!pb) { if (e) g_error_free(e); return; }
        // E-ink: grayscale, like the device will show it.
        gdk_pixbuf_saturate_and_pixelate(pb, pb, 0.0, FALSE);
        A.covers[id] = pb;
        redraw();
    });
}

// Draws a cover fitted into (w x h), bottom-aligned like the Kindle library grid.
static void cover(cairo_t* cr, const Book& b, double x, double y, double w, double h) {
    requestCover(b);
    auto it = A.covers.find(b.id);
    if (it == A.covers.end()) {
        cairo_set_source_rgb(cr, 0.93, 0.93, 0.93);
        cairo_rectangle(cr, x, y, w, h);
        cairo_fill(cr);
        text(cr, x + px(12), y + px(12), b.title, 24, true, 0.3, w - px(24), 4);
        return;
    }
    GdkPixbuf* pb = it->second;
    double iw = gdk_pixbuf_get_width(pb), ih = gdk_pixbuf_get_height(pb);
    double k = std::min(w / iw, h / ih);
    double dw = iw * k, dh = ih * k;
    double dx = x + (w - dw) / 2, dy = y + (h - dh);
    GdkPixbuf* sc = gdk_pixbuf_scale_simple(pb, std::max(1, (int)dw), std::max(1, (int)dh), GDK_INTERP_HYPER);
    gdk_cairo_set_source_pixbuf(cr, sc, dx, dy);
    cairo_paint(cr);
    g_object_unref(sc);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, dx + 0.5, dy + 0.5, dw - 1, dh - 1);
    cairo_stroke(cr);
}

static void openTitle(const Book& b);
static void getLoan(const Book& b);
static void openOfflineLoan();

// Caption lines under a shelf cover: title and author, one line each.
static const double CAPTION = 74;

// A shelf row like the Biblo app's: every cover h tall at its own width (never
// stretched), left to right with `gap` between, with the title and author
// underneath. The row runs off the right edge of the screen, cutting the last
// cover, so it reads as "there is more" (See all has the rest).
static void coverStrip(cairo_t* cr, const std::vector<Book>& books, double x, double y, double h, double gap) {
    double cx = x;
    for (const Book& b : books) {
        if (cx >= A.W) break;
        requestCover(b);
        auto it = A.covers.find(b.id);
        double w = h * 2 / 3;  // placeholder until the cover is in
        if (it != A.covers.end())
            w = std::min(h * 1.5, h * gdk_pixbuf_get_width(it->second) / gdk_pixbuf_get_height(it->second));
        cairo_save(cr);
        cairo_rectangle(cr, cx, y, A.W - cx, h + px(CAPTION + 10));
        cairo_clip(cr);
        cover(cr, b, cx, y, w, h);
        double tw = std::min(w, A.W - cx);
        text(cr, cx, y + h + px(10), b.title, 24, true, 0, tw, 1);
        text(cr, cx, y + h + px(42), b.author, 22, false, 0.4, tw, 1);
        cairo_restore(cr);
        hit(cx, y, tw, h + px(CAPTION), [b]() { openTitle(b); });
        cx += w + gap;
    }
}

// ---------------------------------------------------------------- chrome

static const double HEADER = 150, NAV = 150, PAGER = 96, MARGIN = 60;

static void goBack() {
    Screen prev = A.back.empty() ? Screen::Home : A.back.back();
    if (!A.back.empty()) A.back.pop_back();
    go(prev);
}

static void header(cairo_t* cr, const std::string& title, bool canGoBack, bool menu = true) {
    double x = px(MARGIN);
    if (canGoBack) {
        icon(cr, Icon::Back, px(30), px(HEADER / 2 - 28), px(56), true);
        hit(0, 0, px(130), px(HEADER), goBack);
        x = px(110);
    }
    PangoLayout* l = layout(cr, title, 52, true, A.W - x - px(160), 1);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_move_to(cr, x, (px(HEADER) - lh) / 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    // The main screens close the app with ✕, as KOReader closes the plugin;
    // pushed screens go back instead.
    if (menu && !canGoBack) {
        icon(cr, Icon::Close, A.W - px(96), px(HEADER / 2 - 24), px(48), true);
        hit(A.W - px(150), 0, px(150), px(HEADER), []() { gtk_main_quit(); });
    }
    rule(cr, 0, px(HEADER) - px(2), A.W, 0.8);
}

// The tab a pushed screen belongs to, for the nav bar highlight.
static Screen rootTab() {
    if (A.screen == Screen::Title || A.screen == Screen::Shelf || A.screen == Screen::Category || A.screen == Screen::Editions ||
        A.screen == Screen::Filters || A.screen == Screen::Messages || A.screen == Screen::Message ||
        A.screen == Screen::Settings || A.screen == Screen::EditContact || A.screen == Screen::ChangePin ||
        A.screen == Screen::Help)
        return A.back.empty() ? Screen::Home : A.back.front();
    return A.screen;
}

static void bottomNav(cairo_t* cr) {
    double y = A.H - px(NAV);
    rule(cr, 0, y, A.W, 0.8);
    struct Tab { Icon ic; const char* label; Screen sc; };
    Tab tabs[] = {{Icon::Home, "Home", Screen::Home}, {Icon::Search, "Search", Screen::Search},
                  {Icon::Book, "My Loans", Screen::Loans}, {Icon::Person, "Account", Screen::Account}};
    double tw = A.W / 4.0;
    Screen root = rootTab();
    for (int i = 0; i < 4; ++i) {
        bool sel = root == tabs[i].sc;
        double cx = tw * i + tw / 2;
        if (sel) {
            cairo_set_source_rgb(cr, 0, 0, 0);
            cairo_rectangle(cr, cx - px(70), y, px(140), px(6));
            cairo_fill(cr);
        }
        icon(cr, tabs[i].ic, cx - px(28), y + px(24), px(56), sel);
        std::string label = tr(tabs[i].label);
        double lw = textWidth(cr, label, 28, sel);
        text(cr, cx - lw / 2, y + px(88), label, 28, sel);
        Screen target = tabs[i].sc;
        hit(tw * i, y, tw, px(NAV), [target]() { A.back.clear(); go(target); });
    }
}

// "‹  Page 1 of 3  ›" just above the tab bar, as in the Kindle library.
static void pager(cairo_t* cr, int pages) {
    if (pages <= 1) return;
    double y = A.H - px(NAV) - px(PAGER);
    std::string label = trf("Page %1 of %2", {(long long)A.page + 1, (long long)pages});
    double lw = textWidth(cr, label, 30, false);
    text(cr, (A.W - lw) / 2, y + px(28), label, 30);
    bool prev = A.page > 0, next = A.page + 1 < pages;
    if (prev) {
        icon(cr, Icon::Prev, A.W / 2 - lw / 2 - px(110), y + px(20), px(52));
        hit(0, y, A.W / 2 - lw / 2 - px(20), px(PAGER), []() { A.page--; redraw(); });
    }
    if (next) {
        icon(cr, Icon::Next, A.W / 2 + lw / 2 + px(58), y + px(20), px(52));
        hit(A.W / 2 + lw / 2 + px(20), y, A.W, px(PAGER), []() { A.page++; redraw(); });
    }
}

static double contentTop() { return px(HEADER); }
static double contentBottom() { return A.H - px(NAV) - px(PAGER); }

static void centerMessage(cairo_t* cr, const std::string& msg) {
    double y = (contentTop() + contentBottom()) / 2 - px(40);
    text(cr, px(MARGIN), y, msg, 34, false, 0.35, A.W - 2 * px(MARGIN), 3, true);
}

// ---------------------------------------------------------------- screens

static void openTitle(const Book& b) {
    A.back.push_back(A.screen);
    A.title = b;
    A.titleLoaded = false;
    go(Screen::Title);
}

static void openShelf(const Shelf& sh) {
    A.back.push_back(A.screen);
    A.shelf = sh;
    go(Screen::Shelf);
}

static void openRelated(const Related& r) {
    A.back.push_back(A.screen);
    A.shelf = Shelf{r.title, {}};
    A.loading = true;
    go(Screen::Shelf);
    std::string url = r.url;
    async<std::pair<std::vector<Book>, std::string>>(
        [url]() { std::string e; auto l = A.core->related(url, e); return std::make_pair(l, e); },
        [](auto r2) { A.loading = false; A.shelf.items = r2.first; A.status = r2.second; redraw(); });
}

static std::string formatName(const std::string& f) {
    if (f == "ebook") return tr("E-book");
    if (f == "audiobook") return tr("Audiobook");
    if (f == "podcast") return tr("Podcast");
    return tr("Other");
}

static std::string formatList(const Book& b) {
    std::string out;
    for (const auto& f : b.formats) out += (out.empty() ? "" : " · ") + formatName(f);
    return out;
}

// A list row in the Kindle library's list view: cover, title, author, detail lines.
// `compact`: a shorter row for long lists (search, shelves), so four fit a page.
static double bookRow(cairo_t* cr, const Book& b, double y, const std::string& detail,
                      const std::string& action, std::function<void()> onAction, bool compact = false) {
    double rowH = compact ? px(236) : px(270), cw = compact ? px(132) : px(150), ch = compact ? px(198) : px(225);
    double x = px(MARGIN);
    cover(cr, b, x, y + (rowH - ch) / 2, cw, ch);
    double tx = x + cw + px(40);
    double btnW = action.empty() ? 0 : px(240);
    double tw = A.W - tx - px(MARGIN) - (btnW ? btnW + px(30) : 0);
    double ty = y + (compact ? px(20) : px(28));
    ty += text(cr, tx, ty, b.title, compact ? 36 : 38, true, 0, tw, compact ? 1 : 2) + px(6);
    if (!b.author.empty()) ty += text(cr, tx, ty, b.author, 32, false, 0.15, tw, 1) + px(10);
    if (!detail.empty()) text(cr, tx, ty, detail, 28, false, 0.35, tw, 2);
    Book copy = b;
    hit(x, y, A.W - 2 * px(MARGIN) - (btnW ? btnW + px(30) : 0), rowH, [copy]() { openTitle(copy); });
    if (!action.empty()) {
        double bx = A.W - px(MARGIN) - btnW, by = y + (rowH - px(84)) / 2;
        if (onAction) button(cr, bx, by, btnW, px(84), action, false, onAction);
        else text(cr, bx, by + px(22), action, 30, false, 0.35, btnW, 1);
    }
    rule(cr, px(MARGIN), y + rowH, A.W - 2 * px(MARGIN), 0.85);
    return rowH;
}

static int rowsPerPage(double top, double rowH = 272) { return std::max(1, (int)((contentBottom() - top) / px(rowH + 2))); }

// Rows of books, paged.
static void bookList(cairo_t* cr, const std::vector<Book>& list, double y,
                     std::function<std::string(const Book&)> detail) {
    int per = rowsPerPage(y, 236);
    int pages = ((int)list.size() + per - 1) / per;
    A.page = std::min(A.page, std::max(0, pages - 1));
    for (int i = A.page * per; i < (int)list.size() && i < (A.page + 1) * per; ++i)
        y += bookRow(cr, list[i], y, detail(list[i]), "", nullptr, true);
    pager(cr, pages);
}

static std::string searchDetail(const Book& b) {
    std::string d = b.year;
    std::string f = formatList(b);
    if (!f.empty()) d += (d.empty() ? "" : " · ") + f;
    if (b.blue) d += " · " + tr("Always available");
    return d;
}

// ---------------------------------------------------------------- settings-style lists

// A page of rows in the Kindle Settings style, paged when it doesn't fit.
struct Row {
    enum Kind { Header, Setting, Button, Banner, Note } kind = Setting;
    std::string label, value, sub;
    std::function<void()> fn;
    bool primary = false;
};

static Row header_(const std::string& t) { Row r; r.kind = Row::Header; r.label = t; return r; }
static Row setting(const std::string& label, const std::string& value, std::function<void()> fn = nullptr,
                   const std::string& sub = "") {
    Row r; r.label = label; r.value = value; r.fn = std::move(fn); r.sub = sub; return r;
}
static Row buttonRow(const std::string& label, std::function<void()> fn, bool primary = false) {
    Row r; r.kind = Row::Button; r.label = label; r.fn = std::move(fn); r.primary = primary; return r;
}
static Row banner(const std::string& label, const std::string& sub) {
    Row r; r.kind = Row::Banner; r.label = label; r.sub = sub; return r;
}
static Row note(const std::string& t) { Row r; r.kind = Row::Note; r.label = t; return r; }

static double rowHeight(const Row& r) {
    switch (r.kind) {
    case Row::Header: return px(66);
    case Row::Setting: return r.sub.empty() ? px(104) : px(134);
    case Row::Button: return px(140);
    case Row::Banner: return px(150);
    case Row::Note: return px(96);
    }
    return px(104);
}

// A rounded, outlined box with a bold line and a quiet one: unpaid fees.
static void drawBanner(cairo_t* cr, double y, const std::string& label, const std::string& sub) {
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), h = px(120);
    roundRect(cr, x, y + px(10), w, h, px(14));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(4));
    cairo_stroke(cr);
    text(cr, x + px(30), y + px(28), label, 34, true, 0, w - px(60), 1);
    if (!sub.empty()) text(cr, x + px(30), y + px(76), sub, 28, false, 0.3, w - px(60), 1);
}

static void drawRows(cairo_t* cr, const std::vector<Row>& rows, double top) {
    // Break into pages; a header never ends a page.
    std::vector<size_t> starts{0};
    double y = top;
    for (size_t i = 0; i < rows.size(); ++i) {
        double h = rowHeight(rows[i]);
        double need = h + (rows[i].kind == Row::Header && i + 1 < rows.size() ? rowHeight(rows[i + 1]) : 0);
        if (y + need > contentBottom() && i > starts.back()) { starts.push_back(i); y = top; }
        y += h;
    }
    int pages = (int)starts.size();
    A.page = std::max(0, std::min(A.page, pages - 1));
    size_t from = starts[A.page], to = A.page + 1 < pages ? starts[A.page + 1] : rows.size();
    y = top;
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    for (size_t i = from; i < to; ++i) {
        const Row& r = rows[i];
        double h = rowHeight(r);
        switch (r.kind) {
        case Row::Header: {
            gchar* up = g_utf8_strup(r.label.c_str(), -1);
            text(cr, x, y + px(24), up, 26, true, 0.4, w, 1);
            g_free(up);
            break;
        }
        case Row::Setting: {
            std::string value = r.value;
            bool chevron = value.empty() && r.fn;
            double vw = value.empty() ? (chevron ? px(50) : 0) : std::min(w * 0.55, textWidth(cr, value, 32, false));
            text(cr, x, y + px(30), r.label, 34, true, 0, w - vw - px(30), 1);
            if (!r.sub.empty()) text(cr, x, y + px(80), r.sub, 26, false, 0.4, w - vw - px(30), 1);
            if (!value.empty()) text(cr, x + w - vw, y + px(32), value, 32, false, 0.2, vw, 1);
            if (chevron) icon(cr, Icon::Next, x + w - px(44), y + px(30), px(42));
            rule(cr, x, y + h - px(2), w, 0.85);
            if (r.fn) hit(0, y, A.W, h, r.fn);
            break;
        }
        case Row::Button:
            button(cr, x, y + px(18), w, px(104), r.label, r.primary, r.fn);
            break;
        case Row::Banner:
            drawBanner(cr, y, r.label, r.sub);
            break;
        case Row::Note:
            text(cr, x, y + px(20), r.label, 26, false, 0.4, w, 3);
            break;
        }
        y += h;
    }
    pager(cr, pages);
}

static std::string kroner(double amount) {
    char buf[32];
    if (amount == (long)amount) snprintf(buf, sizeof buf, "%ld kr", (long)amount);
    else snprintf(buf, sizeof buf, "%.2f kr", amount);
    std::string s2 = buf;
    auto dot = s2.find('.');
    if (dot != std::string::npos) s2[dot] = ',';
    return s2;
}

static void openMessages() { A.back.push_back(A.screen); go(Screen::Messages); }
static void openSettings() { A.back.push_back(A.screen); go(Screen::Settings); }

// Library-style text tabs under the header; returns the y below their rule.
static double textTabs(cairo_t* cr, double y, const std::vector<std::pair<std::string, std::string>>& items,
                       const std::string& active, std::function<void(const std::string&)> pick) {
    double x = px(MARGIN);
    for (const auto& [id, label] : items) {
        bool sel = id == active;
        double w = textWidth(cr, label, 32, sel);
        text(cr, x, y, label, 32, sel, sel ? 0 : 0.35);
        if (sel) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x, y + px(52), w, px(5)); cairo_fill(cr); }
        std::string copy = id;
        hit(x - px(20), y - px(20), w + px(40), px(90), [pick, copy]() { pick(copy); });
        x += w + px(56);
    }
    y += px(80);
    rule(cr, 0, y, A.W, 0.85);
    return y;
}

// Shelves of covers from `top`: a title, "See all", a row of covers each.
static void drawShelves(cairo_t* cr, const std::vector<Shelf>& shelves, double top) {
    // Three shelves a page: the covers take what the titles and captions leave.
    double coverH = std::min(px(290), (contentBottom() - top) / 3 - px(60 + CAPTION + 40));
    double shelfH = px(60) + coverH + px(CAPTION + 40);
    int perPage = std::max(1, (int)((contentBottom() - top + 1) / shelfH));
    int pages = ((int)shelves.size() + perPage - 1) / perPage;
    A.page = std::min(A.page, pages - 1);
    double y = top;
    for (int i = A.page * perPage; i < (int)shelves.size() && i < (A.page + 1) * perPage; ++i) {
        const Shelf& sh = shelves[i];
        text(cr, px(MARGIN), y, sh.title, 38, true, 0, A.W - px(MARGIN) - px(260), 1);
        std::string more = trf("See all (%1)", {(long long)sh.items.size()});
        double mw = textWidth(cr, more, 28, false);
        text(cr, A.W - px(MARGIN) - mw, y + px(8), more, 28, false, 0.35);
        Shelf copy = sh;
        hit(A.W - px(MARGIN) - mw - px(20), y - px(10), mw + px(40), px(60), [copy]() { openShelf(copy); });
        y += px(60);
        coverStrip(cr, sh.items, px(MARGIN), y, coverH, px(24));
        y += coverH + px(CAPTION + 40);
    }
    pager(cr, pages);
}

static void loadHomeSection();

static void openCategory(const std::string& id, const std::string& title) {
    A.back.push_back(A.screen);
    A.categoryId = id;
    A.categoryTitle = title;
    A.categoryShelves.clear();
    A.categoryLoaded = false;
    go(Screen::Category);
}

// The curated categories as grey tiles, two to a row and every third row one
// wide tile, like the Biblo app's coloured ones.
static void drawCategoryTiles(cairo_t* cr, double top) {
    static const double greys[] = {0.88, 0.80, 0.92, 0.84, 0.76};
    const auto& cats = A.categories;
    double x = px(MARGIN), bw = A.W - 2 * px(MARGIN), gap = px(30), th = px(240);
    double half = (bw - gap) / 2;
    std::vector<std::pair<size_t, int>> rows;  // first index, count
    for (size_t i = 0, n = 0; i < cats.size(); ++n) {
        int count = n % 3 == 2 ? 1 : (int)std::min<size_t>(2, cats.size() - i);
        rows.push_back({i, count});
        i += count;
    }
    int per = std::max(1, (int)((contentBottom() - top + gap) / (th + gap)));
    int pages = std::max(1, ((int)rows.size() + per - 1) / per);
    A.page = std::min(A.page, pages - 1);
    double y = top;
    for (int r = A.page * per; r < (int)rows.size() && r < (A.page + 1) * per; ++r) {
        for (int k = 0; k < rows[r].second; ++k) {
            size_t idx = rows[r].first + k;
            double tx = x + k * (half + gap), tw = rows[r].second == 1 ? bw : half;
            double g = greys[idx % 5];
            roundRect(cr, tx, y, tw, th, px(24));
            cairo_set_source_rgb(cr, g, g, g);
            cairo_fill(cr);
            PangoLayout* l = layout(cr, cats[idx].second, 38, true, tw - px(64), 2);
            int lw, lh;
            pango_layout_get_pixel_size(l, &lw, &lh);
            g_object_unref(l);
            text(cr, tx + px(32), y + th - px(32) - lh, cats[idx].second, 38, true, 0, tw - px(64), 2);
            auto cat = cats[idx];
            hit(tx, y, tw, th, [cat]() { openCategory(cat.first, cat.second); });
        }
        y += th + gap;
    }
    pager(cr, pages);
}

static int homeIndex() { return A.homeSection == "always" ? 1 : A.homeSection == "categories" ? 2 : 0; }

static void drawHome(cairo_t* cr) {
    header(cr, "Biblo", false);
    double y = textTabs(cr, contentTop() + px(24),
                        {{"discover", tr("Discover")}, {"always", tr("Always available")}, {"categories", tr("Categories")}},
                        A.homeSection, [](const std::string& id) {
                            if (id == A.homeSection) return;
                            A.homeSection = id;
                            A.page = 0;
                            loadHomeSection();
                            redraw();
                        });
    if (!A.homeLoaded[homeIndex()]) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    if (A.homeSection == "categories") {
        if (A.categories.empty()) { centerMessage(cr, A.status.empty() ? tr("Nothing here.") : A.status); return; }
        drawCategoryTiles(cr, y + px(30));
        return;
    }
    const auto& shelves = A.homeSection == "always" ? A.alwaysShelves : A.shelves;
    if (shelves.empty()) { centerMessage(cr, A.status.empty() ? tr("Nothing on this page right now.") : A.status); return; }
    drawShelves(cr, shelves, y + px(30));
}

static void drawCategory(cairo_t* cr) {
    header(cr, A.categoryTitle, true);
    if (!A.categoryLoaded) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    if (A.categoryShelves.empty()) { centerMessage(cr, A.status.empty() ? tr("Nothing in this category yet") : A.status); return; }
    drawShelves(cr, A.categoryShelves, contentTop() + px(30));
}

static void drawShelf(cairo_t* cr) {
    header(cr, A.shelf.title, true);
    if (A.shelf.items.empty()) { centerMessage(cr, A.loading ? tr("Loading…") : (A.status.empty() ? tr("Nothing here.") : A.status)); return; }
    bookList(cr, A.shelf.items, contentTop() + px(10), searchDetail);
}

static void doReturn(const Book& b);
static void doRenew(std::vector<Book> loans);
static void doConvert(const Book& b);

// "Expires in 3 days", Biblo's urgency wording, else the date.
static std::string urgency(int64_t due) {
    int d = daysLeft(due);
    if (d < 0) return tr("Expired");
    if (d == 0) return tr("Expires today");
    if (d == 1) return tr("Expires tomorrow");
    if (d <= 7) return trf("Expires in %1 days", {(long long)d});
    return trf("Expires %1", {formatDate(due)});
}

static void showHowLoansWork() {
    const AccountInfo& a = A.account;
    int days = a.loanDays > 0 ? a.loanDays : 30;
    std::string body = trf(
        "You can borrow up to %1 e-books and %2 audiobooks at a time.\n\n"
        "A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.\n\n"
        "Some titles are always available (\"Bøger, du altid kan låne\"). They don't count toward your loans, but you can have at most %4 of them at once.\n\n"
        "If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.",
        {(long long)a.ebookLoansMax, (long long)a.audioLoansMax, (long long)days, (long long)a.blueMax});
    showPanel(tr("How loans work"), body, {{tr("OK"), nullptr}});
}

// E-books, audiobooks and always-available titles: borrowed and what's left.
static double quotaStrip(cairo_t* cr, double y, double width) {
    const AccountInfo& a = A.account;
    struct Col { const char* label; int used, max; };
    Col cols[] = {{"E-BOOKS", a.ebookLoansUsed, a.ebookLoansMax},
                  {"AUDIOBOOKS", a.audioLoansUsed, a.audioLoansMax},
                  {"ALWAYS AVAILABLE", a.blueUsed, a.blueMax}};
    double w = width / 3.0;
    for (int i = 0; i < 3; ++i) {
        double x = px(MARGIN) + i * w;
        text(cr, x, y, tr(cols[i].label), 24, true, 0.4, w - px(20), 1);
        text(cr, x, y + px(36), trf("%1 borrowed", {(long long)cols[i].used}), 32, true, 0, w - px(20), 1);
        int left = std::max(0, cols[i].max - cols[i].used);
        text(cr, x, y + px(80), trf("%1 left of %2", {(long long)left, (long long)cols[i].max}), 26, false, 0.4, w - px(20), 1);
    }
    return px(126);
}

static void drawLoans(cairo_t* cr) {
    header(cr, tr("My Loans"), false);
    double y = contentTop() + px(24);
    if (A.offlineLoanAvailable) {
        button(cr, px(MARGIN), y, A.W - 2 * px(MARGIN), px(76), tr("Offline book"), false, openOfflineLoan, !A.busy);
        y += px(94);
    }
    if (!A.loansLoaded) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    // Library-style filter tabs, and "How loans work" on the right.
    std::string t1 = trf("Loans (%1)", {(long long)A.loans.size()});
    std::string t2 = trf("Reservations (%1)", {(long long)A.reservations.size()});
    double w1 = textWidth(cr, t1, 32, !A.showReservations);
    text(cr, px(MARGIN), y, t1, 32, !A.showReservations, A.showReservations ? 0.35 : 0);
    double x2 = px(MARGIN) + w1 + px(60);
    double w2 = textWidth(cr, t2, 32, A.showReservations);
    text(cr, x2, y, t2, 32, A.showReservations, A.showReservations ? 0 : 0.35);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_rectangle(cr, A.showReservations ? x2 : px(MARGIN), y + px(52), A.showReservations ? w2 : w1, px(5));
    cairo_fill(cr);
    hit(px(MARGIN) - px(20), y - px(20), w1 + px(40), px(90), []() { A.showReservations = false; A.page = 0; redraw(); });
    hit(x2 - px(20), y - px(20), w2 + px(40), px(90), []() { A.showReservations = true; A.page = 0; redraw(); });
    std::string how = tr("How loans work");
    double hw = std::min(textWidth(cr, how, 28, false), A.W - px(MARGIN) - (x2 + w2 + px(40)));
    if (hw < px(60)) hw = 0;  // no room beside the tabs: the Account page has it too
    if (hw > 0) {
        text(cr, A.W - px(MARGIN) - hw, y + px(4), how, 28, false, 0.35, hw, 1);
        hit(A.W - px(MARGIN) - hw - px(20), y - px(20), hw + px(40), px(90), showHowLoansWork);
    }
    y += px(80);
    rule(cr, 0, y, A.W, 0.85);
    y += px(10);

    if (!A.showReservations) {
        if (A.account.feesOutstanding > 0) {
            drawBanner(cr, y - px(6), trf("Unpaid fees: %1", {kroner(A.account.feesOutstanding)}), tr("Pay at your library or in the Biblo app."));
            y += px(140);
        }
        y += px(14);
        // The quota strip, with Renew all beside it when any loan can be renewed.
        std::vector<Book> renewable;
        for (const auto& b : A.loans) if (b.renewable) renewable.push_back(b);
        double stripW = A.W - 2 * px(MARGIN) - (renewable.empty() ? 0 : px(250));
        if (!renewable.empty())
            button(cr, A.W - px(MARGIN) - px(230), y + px(22), px(230), px(80), A.busy ? tr("Renewing…") : tr("Renew all"), false,
                   [renewable]() { doRenew(renewable); }, !A.busy);
        y += quotaStrip(cr, y, stripW);
        if (!A.status.empty()) {
            text(cr, px(MARGIN), y + px(8), A.status, 28, false, 0.35, A.W - 2 * px(MARGIN), 2);
            y += px(78);
        }
        rule(cr, 0, y, A.W, 0.85);
        if (A.loans.empty()) { centerMessage(cr, tr("No loans right now.\nBorrow a book from Home or Search.")); return; }
        int per = rowsPerPage(y);
        int pages = ((int)A.loans.size() + per - 1) / per;
        A.page = std::min(A.page, pages - 1);
        for (int i = A.page * per; i < (int)A.loans.size() && i < (A.page + 1) * per; ++i) {
            const Book& b = A.loans[i];
            std::string detail = urgency(b.expires);
            if (shared() && !b.ownerName.empty()) detail = firstName(b.ownerName) + " · " + detail;
            if (b.blue) detail += "\n" + tr("Always available");
            if (!A.core->mocked() && b.loanFormat == "ebook")
                y += bookRow(cr, b, y, detail, tr("Read"), [b]() { getLoan(b); });
            else if (b.renewable) y += bookRow(cr, b, y, detail, tr("Renew"), [b]() { doRenew({b}); });
            // Real returns aren't built yet; only the demo accounts return here.
            else if (A.core->mocked()) y += bookRow(cr, b, y, detail, tr("Return"), [b]() { doReturn(b); });
            else y += bookRow(cr, b, y, detail, "", nullptr);
        }
        pager(cr, pages);
        return;
    }

    // Reservations: ready to borrow first, then the queue, each with a header.
    std::vector<Book> ready, waiting;
    for (const auto& b : A.reservations) (b.status == "ready" ? ready : waiting).push_back(b);
    if (ready.empty() && waiting.empty()) { centerMessage(cr, tr("No reservations.\nReserve a book that's out, and borrow it when it's your turn.")); return; }
    struct Item { bool header; std::string label; Book book; bool isReady; };
    std::vector<Item> items;
    if (!ready.empty()) {
        items.push_back({true, trf("READY TO BORROW (%1)", {(long long)ready.size()}), {}, true});
        for (const auto& b : ready) items.push_back({false, "", b, true});
    }
    if (!waiting.empty()) {
        items.push_back({true, trf("IN QUEUE (%1)", {(long long)waiting.size()}), {}, false});
        for (const auto& b : waiting) items.push_back({false, "", b, false});
    }
    double top = y, headerH = px(70), rowH = px(272);
    std::vector<size_t> starts{0};
    double yy = top;
    for (size_t i = 0; i < items.size(); ++i) {
        double h = items[i].header ? headerH + rowH : rowH;  // keep a header with its first row
        if (yy + h > contentBottom() && i > starts.back()) { starts.push_back(i); yy = top; }
        yy += items[i].header ? headerH : rowH;
    }
    int pages = (int)starts.size();
    A.page = std::max(0, std::min(A.page, pages - 1));
    size_t from = starts[A.page], to = A.page + 1 < pages ? starts[A.page + 1] : items.size();
    for (size_t i = from; i < to; ++i) {
        const Item& it = items[i];
        if (it.header) {
            text(cr, px(MARGIN), y + px(24), it.label, 26, true, 0.4);
            y += headerH;
            continue;
        }
        const Book& b = it.book;
        std::string who = shared() && !b.ownerName.empty() ? firstName(b.ownerName) + " · " : "";
        if (it.isReady) {
            std::string detail = who + (b.readyUntil > 0 ? trf("Borrow by %1", {formatDate(b.readyUntil)}) : tr("Ready to borrow"));
            y += bookRow(cr, b, y, detail, tr("Borrow"), [b]() { doConvert(b); });
        } else {
            std::string detail = who;
            if (b.queuePosition > 0) detail += trf("%1 ahead of you in the queue", {(long long)b.queuePosition});
            else if (b.expectedDate > 0) detail += trf("Expected around %1", {formatDate(b.expectedDate)});
            else detail += tr("In the queue");
            y += bookRow(cr, b, y, detail, "", nullptr);
        }
    }
    pager(cr, pages);
}

// The search filters in effect: the facet choices, plus e-books only.
static biblo::json activeFilters() {
    biblo::json f = A.filters;
    if (A.ebooksOnly) f["materialTypesGeneral"] = biblo::json::array({"e-bøger"});
    return f;
}

static int filterCount() {
    int n = 0;
    for (const auto& [k, v] : A.filters.items()) n += v.is_array() ? (int)v.size() : 0;
    return n;
}

static std::string prefsPath() { return A.core->dataDir() + "/search-prefs"; }

static void loadPrefs() {
    FILE* f = fopen(prefsPath().c_str(), "r");
    if (!f) return;
    char buf[64] = {0};
    if (fgets(buf, sizeof buf, f)) A.ebooksOnly = std::string(buf).rfind("ebooks=0", 0) != 0;
    fclose(f);
}

static void savePrefs() {
    FILE* f = fopen(prefsPath().c_str(), "w");
    if (!f) return;
    fputs(A.ebooksOnly ? "ebooks=1\n" : "ebooks=0\n", f);
    fclose(f);
}

static void loadRecent() {
    std::string e;
    biblo::json r = A.core->call("recent_searches", biblo::json::object(), e);
    A.recent.clear();
    if (r.is_array()) for (const auto& q : r) if (q.is_string()) A.recent.push_back(q);
}

static void runSearch(const std::string& q, const std::string& type = "") {
    A.query = q;
    A.queryType = type;
    A.suggestions.clear();
    if (A.suggestTimer) { g_source_remove(A.suggestTimer); A.suggestTimer = 0; }
    A.results.clear();
    A.page = 0;
    A.loading = true;
    A.status.clear();
    A.facetsLoaded = false;
    gtk_entry_set_text(GTK_ENTRY(A.searchEntry), q.c_str());
    redraw();
    biblo::json filters = activeFilters();
    async<std::pair<std::vector<Book>, std::pair<int, std::string>>>(
        [q, filters, type]() {
            std::string err;
            int total = 0;
            auto r = A.core->search(q, 0, total, err, filters, type);
            return std::make_pair(r, std::make_pair(total, err));
        },
        [](auto r) {
            A.loading = false;
            A.results = r.first;
            A.resultsTotal = r.second.first;
            A.status = r.second.second;
            if (A.status.empty() && A.results.empty()) A.status = trf("Nothing found for “%1”.", {A.query});
            loadRecent();
            redraw();
        });
}

// Typing in the search field asks for suggestions once the typing pauses, like
// the Biblo app's autocomplete. A late answer for older text is dropped.
static void onSearchTyped(GtkEditable*, gpointer) {
    if (A.suggestTimer) { g_source_remove(A.suggestTimer); A.suggestTimer = 0; }
    std::string text = gtk_entry_get_text(GTK_ENTRY(A.searchEntry));
    if (text == A.query || text.size() < 2) {
        if (!A.suggestions.empty()) { A.suggestions.clear(); redraw(); }
        return;
    }
    A.suggestTimer = g_timeout_add(400, +[](gpointer) -> gboolean {
        A.suggestTimer = 0;
        std::string text = gtk_entry_get_text(GTK_ENTRY(A.searchEntry));
        async<std::vector<Suggestion>>([text]() { return A.core->suggest(text); },
            [text](std::vector<Suggestion> s) {
                if (text != gtk_entry_get_text(GTK_ENTRY(A.searchEntry)) || text == A.query) return;
                A.suggestions = s;
                redraw();
            });
        return FALSE;
    }, nullptr);
}

static std::string kindLabel(const std::string& kind) {
    if (kind == "author") return tr("Author");
    if (kind == "subject") return tr("Subject");
    if (kind == "title") return tr("Title");
    return "";
}

// A rounded chip: filled black when on.
static double toggleChip(cairo_t* cr, double x, double y, const std::string& label, bool on, std::function<void()> fn) {
    double w = textWidth(cr, label, 28, true) + px(48), h = px(64);
    roundRect(cr, x, y, w, h, px(32));
    cairo_set_source_rgb(cr, 0, 0, 0);
    if (on) cairo_fill(cr);
    else { cairo_set_line_width(cr, px(3)); cairo_stroke(cr); }
    double g = on ? 1.0 : 0.0;
    text(cr, x + px(24), y + px(14), label, 28, true, g);
    hit(x, y - px(10), w, h + px(20), fn);
    return w;
}

static void drawSearch(cairo_t* cr) {
    header(cr, tr("Search"), false);
    // Kindle-style search field: rounded box, magnifier, real GtkEntry on top.
    double bx = px(MARGIN), by = contentTop() + px(30), bw = A.W - 2 * px(MARGIN), bh = px(100);
    roundRect(cr, bx, by, bw, bh, px(14));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    icon(cr, Icon::Search, bx + px(28), by + px(25), px(50));
    gtk_fixed_move(GTK_FIXED(A.fixed), A.searchEntry, (int)(bx + px(100)), (int)(by + px(18)));
    gtk_widget_set_size_request(A.searchEntry, (int)(bw - px(130)), (int)(bh - px(36)));
    double y = by + bh + px(24);
    // E-books only (remembered) and the facet filters, with the result count
    // on the same line so four results fit a page.
    double cx = px(MARGIN);
    cx += toggleChip(cr, cx, y, A.ebooksOnly ? tr("✓ E-books only") : tr("E-books only"), A.ebooksOnly, []() {
        A.ebooksOnly = !A.ebooksOnly;
        savePrefs();
        if (!A.query.empty()) runSearch(A.query, A.queryType); else redraw();
    }) + px(20);
    int nf = filterCount();
    cx += toggleChip(cr, cx, y, nf ? trf("Filters (%1)", {(long long)nf}) : tr("Filters"), nf > 0, []() {
        if (A.query.empty()) { A.status = tr("Search first, then narrow the results."); redraw(); return; }
        A.back.push_back(Screen::Search);
        go(Screen::Filters);
    }) + px(30);
    if (!A.query.empty() && !A.loading && A.status.empty()) {
        std::string n = A.resultsTotal == 1 ? trf("%1 result", {(long long)A.resultsTotal})
                                            : trf("%1 results", {(long long)A.resultsTotal});
        double room = A.W - px(MARGIN) - cx;
        double nw = std::min(room, textWidth(cr, n, 28, false));
        if (room > px(80)) text(cr, A.W - px(MARGIN) - nw, y + px(16), n, 28, false, 0.35, nw, 1);
    }
    y += px(84);
    rule(cr, 0, y, A.W, 0.85);
    if (!A.suggestions.empty()) {
        // Suggestions while typing: what it is on the right, tap to search it.
        for (size_t i = 0; i < A.suggestions.size() && y + px(96) <= contentBottom(); ++i) {
            Suggestion s = A.suggestions[i];
            std::string kind = kindLabel(s.kind);
            double kw = textWidth(cr, kind, 26, false);
            icon(cr, Icon::Search, px(MARGIN), y + px(26), px(40));
            text(cr, px(MARGIN) + px(70), y + px(26), s.label, 34, false, 0,
                 A.W - 2 * px(MARGIN) - px(100) - kw, 1);
            text(cr, A.W - px(MARGIN) - kw, y + px(32), kind, 26, false, 0.45);
            hit(0, y, A.W, px(96), [s]() { runSearch(s.query, s.type); });
            y += px(96);
            rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
        }
        return;
    }
    if (A.loading) { centerMessage(cr, tr("Searching…")); return; }
    if (A.results.empty()) {
        if (A.query.empty() && !A.recent.empty()) {
            // Recent searches, tap to run one again.
            text(cr, px(MARGIN), y + px(30), tr("RECENT SEARCHES"), 26, true, 0.4);
            y += px(80);
            for (size_t i = 0; i < A.recent.size() && y + px(96) <= contentBottom(); ++i) {
                std::string q = A.recent[i];
                icon(cr, Icon::Search, px(MARGIN), y + px(26), px(40));
                text(cr, px(MARGIN) + px(70), y + px(26), q, 34, false, 0, A.W - 2 * px(MARGIN) - px(70), 1);
                hit(0, y, A.W, px(96), [q]() { runSearch(q); });
                y += px(96);
                rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
            }
            return;
        }
        centerMessage(cr, A.status.empty() ? tr("Search the library by title, author or subject.") : A.status);
        return;
    }
    bookList(cr, A.results, y, searchDetail);
}

// "george orwell" -> "George Orwell" (UTF-8 aware, for names the catalogue
// keeps in lower case).
static std::string titleCase(const std::string& in) {
    std::string out;
    bool start = true;
    for (const char* p = in.c_str(); *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (start) c = g_unichar_totitle(c);
        char buf[8];
        out.append(buf, g_unichar_to_utf8(c, buf));
        start = g_unichar_isspace(c) || c == '-';
    }
    return out;
}

static void toggleFilter(const std::string& id, const std::string& key) {
    bool on = false;
    if (A.filters.contains(id))
        for (const auto& k : A.filters[id]) if (k == key) on = true;
    if (on) {
        biblo::json keep = biblo::json::array();
        for (const auto& k : A.filters[id]) if (k != key) keep.push_back(k);
        if (keep.empty()) A.filters.erase(id); else A.filters[id] = keep;
    } else {
        if (!A.filters.contains(id)) A.filters[id] = biblo::json::array();
        A.filters[id].push_back(key);
    }
    redraw();
}

// Biblo's "Tilpas": narrow a search by the facets the library offers for it,
// as groups of chips, with Clear and Show results at the bottom. The format
// facets are left out; the E-books only chip covers those.
static void drawFilters(cairo_t* cr) {
    header(cr, tr("Filters"), true);
    if (!A.facetsLoaded) { centerMessage(cr, tr("Loading filters…")); return; }
    struct Chip { std::string label, id, key; bool on; };
    struct Section { std::string label; std::vector<Chip> chips; bool toggle = false; };
    static const std::vector<std::string> order{"canAlwaysBeLoaned", "childrenOrAdults", "fictionNonfiction", "age",
                                                "genreAndForm", "mainLanguages", "creators", "subjects", "year"};
    static const std::map<std::string, std::string> names{
        {"canAlwaysBeLoaned", "Only titles that are always available"}, {"childrenOrAdults", "Children or adults"},
        {"creators", "Author"}, {"fictionNonfiction", "Fiction or non-fiction"}, {"genreAndForm", "Genre"},
        {"mainLanguages", "Language"}, {"subjects", "Subjects"}, {"year", "Year published"}, {"age", "Age"}};
    static const std::map<std::string, std::string> terms{
        {"FICTION", "Fiction"}, {"NONFICTION", "Non-fiction"}, {"til voksne", "For adults"}, {"til børn", "For children"}};
    std::vector<Section> sections;
    for (const auto& id : order) {
        for (const auto& f : A.facets) {
            if (f.value("id", "") != id) continue;
            Section sec;
            sec.label = names.count(id) ? tr(names.at(id).c_str()) : f.value("name", id);
            sec.toggle = id == "canAlwaysBeLoaned";
            std::set<std::string> seen;
            for (const auto& v : f.value("values", biblo::json::array())) {
                std::string key = v.value("key", ""), term = v.value("term", "");
                if (term.empty()) term = key;
                if (key == "NOT_SPECIFIED" || (sec.toggle && key != "true")) continue;
                if (terms.count(key)) term = tr(terms.at(key).c_str());
                if (id == "creators") term = titleCase(term);
                else if (id == "age" && !i18n::danish()) {  // "for 8 år" -> "Age 8"
                    auto d = term.find_first_of("0123456789");
                    if (d != std::string::npos) term = trf("Age %1", {term.substr(d, term.find_first_not_of("0123456789-", d) - d)});
                } else if (!term.empty() && (unsigned char)term[0] < 0x80) term[0] = (char)std::toupper((unsigned char)term[0]);
                gchar* fold = g_utf8_casefold(term.c_str(), -1);
                bool dup = !seen.insert(fold).second;
                g_free(fold);
                if (dup) continue;
                bool on = false;
                if (A.filters.contains(id))
                    for (const auto& k : A.filters[id]) if (k == key) on = true;
                sec.chips.push_back({term, id, key, on});
                if (sec.chips.size() == 8) break;
            }
            if (id == "age")  // "for 8 år" before "for 10 år"
                std::stable_sort(sec.chips.begin(), sec.chips.end(), [](const Chip& a, const Chip& b) {
                    auto num = [](const std::string& t) { auto d = t.find_first_of("0123456789");
                                                          return d == std::string::npos ? 999 : std::atoi(t.c_str() + d); };
                    return num(a.label) < num(b.label);
                });
            if (!sec.chips.empty()) sections.push_back(sec);
        }
    }
    if (sections.empty()) { centerMessage(cr, tr("No filters for this search.")); }

    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    double barH = px(100), barY = contentBottom() - barH - px(10);
    double chipH = px(72), gap = px(16);
    // Height of a section, wrapping its chips into lines.
    auto height = [&](const Section& sec) {
        if (sec.toggle) return px(120);
        double cx = 0, lines = 1;
        for (const auto& c : sec.chips) {
            double cw = std::min(w, textWidth(cr, c.label, 30, false) + px(56));
            if (cx > 0 && cx + cw > w) { lines++; cx = 0; }
            cx += cw + gap;
        }
        return px(70) + lines * (chipH + gap) + px(24);
    };
    // Whole sections per page.
    std::vector<int> pageStart{0};
    double top = contentTop() + px(20), yy = top;
    for (size_t i = 0; i < sections.size(); ++i) {
        double h = height(sections[i]);
        if (yy + h > barY - px(10) && yy > top) { pageStart.push_back((int)i); yy = top; }
        yy += h;
    }
    int pages = (int)pageStart.size();
    A.page = std::min(A.page, pages - 1);
    int from = pageStart[A.page], to = A.page + 1 < pages ? pageStart[A.page + 1] : (int)sections.size();
    double y = top;
    for (int i = from; i < to; ++i) {
        const Section& sec = sections[i];
        if (i > from) rule(cr, x, y - px(12), w, 0.88);
        if (sec.toggle) {
            const Chip& c = sec.chips[0];
            text(cr, x, y + px(30), sec.label, 32, false, 0, w - px(150), 1);
            double sw = px(110), sh = px(60), sx = x + w - sw, sy = y + px(22);
            roundRect(cr, sx, sy, sw, sh, sh / 2);
            cairo_set_source_rgb(cr, 0, 0, 0);
            if (c.on) cairo_fill(cr); else { cairo_set_line_width(cr, px(3)); cairo_stroke(cr); }
            double kr = sh / 2 - px(8);
            cairo_arc(cr, c.on ? sx + sw - sh / 2 : sx + sh / 2, sy + sh / 2, kr, 0, 2 * M_PI);
            if (c.on) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 0.6, 0.6, 0.6);
            cairo_fill(cr);
            std::string id = c.id, key = c.key;
            hit(0, y, A.W, px(110), [id, key]() { toggleFilter(id, key); });
            y += height(sec);
            continue;
        }
        text(cr, x, y + px(14), sec.label, 28, false, 0.4, w, 1);
        double cx = 0, cy = y + px(70);
        for (const auto& c : sec.chips) {
            double cw = std::min(w, textWidth(cr, c.label, 30, false) + px(56));
            if (cx > 0 && cx + cw > w) { cx = 0; cy += chipH + gap; }
            roundRect(cr, x + cx + px(1.5), cy + px(1.5), cw - px(3), chipH - px(3), px(14));
            cairo_set_source_rgb(cr, 0, 0, 0);
            if (c.on) cairo_fill(cr); else { cairo_set_line_width(cr, px(2)); cairo_stroke(cr); }
            text(cr, x + cx + px(28), cy + px(16), c.label, 30, false, c.on ? 1 : 0, cw - px(56), 1);
            std::string id = c.id, key = c.key;
            hit(x + cx, cy, cw, chipH, [id, key]() { toggleFilter(id, key); });
            cx += cw + gap;
        }
        y += height(sec);
    }
    // The bar: Clear and Show results, always in the same place.
    double half = (w - px(20)) / 2;
    button(cr, x, barY, half, barH, tr("Clear"), false, []() { A.filters = biblo::json::object(); redraw(); },
           filterCount() > 0);
    button(cr, x + half + px(20), barY, half, barH, tr("Show results"), true, []() { goBack(); runSearch(A.query, A.queryType); });
    if (pages > 1) pager(cr, pages);
}

// ---------------------------------------------------------------- title actions

static void afterAccountChange(const std::string& err, const std::string& ok) {
    A.busy = false;
    A.loansLoaded = false;
    A.accountLoaded = false;
    if (!err.empty()) { A.status = err; redraw(); return; }
    std::string id = A.title.id;
    std::string msg = ok;
    // Reload the title so it shows the new state.
    async<std::pair<std::optional<Book>, std::string>>(
        [id]() { std::string e; auto b = A.core->work(id, e); return std::make_pair(b, e); },
        [msg](auto r) {
            if (r.first) { Book keep = A.title; A.title = *r.first; if (A.title.coverUrl.empty()) A.title.coverUrl = keep.coverUrl; }
            A.status = msg;
            redraw();
        });
}

static void borrowAs(const std::string& accountId) {
    A.busy = true;
    A.status.clear();
    std::string id = A.title.id;
    redraw();
    async<std::string>([id, accountId]() { std::string e; A.core->borrow(id, accountId, e); return e; },
                       [](std::string err) { afterAccountChange(err, tr("Borrowed. It's on My Loans.")); });
}

static void reserveAs(const std::string& accountId) {
    A.busy = true;
    std::string id = A.title.id;
    redraw();
    async<std::string>([id, accountId]() { std::string e; A.core->reserve(id, accountId, e); return e; },
                       [](std::string err) { afterAccountChange(err, tr("Reserved. You'll get it when it's your turn.")); });
}

// On a shared device, ask whose card to use; with one person, just go.
static void chooseThen(bool reserve) {
    loadPeople();
    if (!shared()) { reserve ? reserveAs("") : borrowAs(""); return; }
    A.chooser = {};
    A.chooser.reserve = reserve;
    auto people = A.people;
    async<std::vector<App::Choice>>([people]() {
        std::vector<App::Choice> out;
        for (const auto& p : people) {
            std::string e;
            AccountInfo a = A.core->account(e, p.id);
            out.push_back({p, trf("%1 of %2 loans used", {(long long)a.ebookLoansUsed, (long long)a.ebookLoansMax})});
        }
        return out;
    }, [](std::vector<App::Choice> opts) { A.chooser.options = opts; A.chooser.open = true; redraw(); });
}

static void doBorrow() {
    if (!A.core->loggedIn()) { A.back.push_back(A.screen); go(Screen::Login); return; }
    chooseThen(false);
}

static void doReserve() {
    if (!A.core->loggedIn()) { A.back.push_back(A.screen); go(Screen::Login); return; }
    chooseThen(true);
}

static void doReturn(const Book& b) {
    A.busy = true;
    std::string loanId = b.loanId, owner = b.ownerId;
    redraw();
    async<std::string>([loanId, owner]() { std::string e; A.core->returnLoan(loanId, owner, e); return e; },
                       [](std::string err) {
                           A.busy = false;
                           A.loansLoaded = false;
                           A.accountLoaded = false;
                           if (!err.empty()) { A.status = err; redraw(); return; }
                           if (A.screen == Screen::Title) afterAccountChange("", tr("Returned."));
                           else go(A.screen);
                       });
}

static void doFavorite() {
    if (!A.core->loggedIn()) { A.back.push_back(A.screen); go(Screen::Login); return; }
    bool on = !A.title.favorite;
    A.title.favorite = on;
    std::string id = A.title.id;
    redraw();
    async<std::string>([id, on]() { std::string e; A.core->setFavorite(id, on, e); return e; },
                       [](std::string err) { if (!err.empty()) { A.status = err; redraw(); } });
}

static void doRenew(std::vector<Book> loans) {
    if (loans.empty()) return;
    A.busy = true;
    redraw();
    // Renew per owner: on a shared Kindle the loans can be on different cards.
    async<std::string>([loans]() {
        std::map<std::string, biblo::json> byOwner;
        for (const auto& b : loans) byOwner[b.ownerId].push_back(b.loanId);
        std::string err;
        for (auto& [owner, ids] : byOwner) {
            biblo::json args{{"loanIds", ids}};
            if (!owner.empty()) args["account"] = owner;
            A.core->call("renew", args, err);
        }
        return err;
    }, [n = loans.size()](std::string err) {
        A.busy = false;
        A.loansLoaded = false;
        std::string ok = n == 1 ? tr("Renewed. The loan runs 30 more days.") : trf("Renewed %1 loans.", {(long long)n});
        if (A.screen == Screen::Title) { afterAccountChange(err, ok); return; }
        go(A.screen);
        A.status = err.empty() ? ok : err;
        redraw();
    });
}

static void doConvert(const Book& b) {
    A.busy = true;
    redraw();
    std::string rid = b.reservationId, owner = b.ownerId;
    async<std::string>([rid, owner]() {
        std::string e;
        biblo::json args{{"reservationId", rid}};
        if (!owner.empty()) args["account"] = owner;
        A.core->call("convert_reservation", args, e);
        return e;
    }, [](std::string err) {
        A.busy = false;
        A.loansLoaded = false;
        A.accountLoaded = false;
        if (A.screen == Screen::Loans) { A.showReservations = err.empty() ? false : A.showReservations; go(Screen::Loans); }
        A.status = err.empty() ? tr("Borrowed. It's on My Loans.") : err;
        redraw();
    });
}

// ---------------------------------------------------------------- samples

static std::string docsDir() {
    const char* d = getenv("BIBLO_DOCUMENTS");
    return d ? d : A.core->dataDir() + "/documents";
}

static void refreshOfflineLoanAvailable() {
    std::string ignored;
    const auto answer = A.core->call("offline_loan_available", {}, ignored);
    A.offlineLoanAvailable = answer.is_object() && answer.value("available", false);
}


static void showProtectedLoan(const std::string& title, const biblo::json& book) {
    const biblo::json labels{
        {"lang", i18n::danish() ? "da" : "en"}, {"back", tr("Back")},
        {"contents", tr("Contents")}, {"settings", tr("Reading settings")},
        {"previous", tr("Previous page")}, {"next", tr("Next page")}, {"dismiss", tr("Close")},
        {"font", tr("Text size")}, {"smaller", tr("Smaller text")}, {"larger", tr("Larger text")},
        {"page", tr("Page %1 of %2")}, {"loading", tr("Opening the e-book…")},
        {"save", tr("Save offline")}, {"saving", tr("Saving…")}, {"saved", tr("Saved for offline reading")},
        {"saveError", tr("Could not save the offline book.")}, {"error", tr("Could not open the e-book.")}
    };
    const auto result = runReaderView(GTK_WINDOW(A.window), *A.core, title, book, labels);
    if (result == ReaderExit::Expired) A.status = tr("This reading session has ended");
    else if (result == ReaderExit::Failed) A.status = tr("Could not open the e-book.");
    std::string ignored;
    A.core->call("close_loan_reader", {{"reader", book.value("reader", "")}}, ignored);
    refreshOfflineLoanAvailable();
}

static void readSavedLoan(bool recheck) {
    if (A.busy) return;
    A.busy = true;
    A.status.clear();
    redraw();
    struct Opened { biblo::json book; std::string error, code; };
    async<Opened>([recheck]() {
        Opened opened;
        opened.book = A.core->call("open_offline_loan", {{"recheck", recheck}}, opened.error, &opened.code);
        return opened;
    }, [recheck](Opened opened) {
        A.status = std::move(opened.error);
        refreshOfflineLoanAvailable();
        bool check = false;
        if (!opened.book.is_null()) showProtectedLoan(opened.book.value("title", ""), opened.book);
        else if (!A.status.empty()) {
            const bool offerCheck = !recheck && opened.code == "reader_recheck";
            auto* notice = gtk_message_dialog_new(GTK_WINDOW(A.window), GTK_DIALOG_MODAL,
                GTK_MESSAGE_INFO, offerCheck ? GTK_BUTTONS_NONE : GTK_BUTTONS_OK, "%s", A.status.c_str());
            if (offerCheck) {
                gtk_dialog_add_button(GTK_DIALOG(notice), tr("Cancel").c_str(), GTK_RESPONSE_CANCEL);
                gtk_dialog_add_button(GTK_DIALOG(notice), tr("Check with Biblo").c_str(), GTK_RESPONSE_APPLY);
            }
            check = gtk_dialog_run(GTK_DIALOG(notice)) == GTK_RESPONSE_APPLY;
            gtk_widget_destroy(notice);
        }
        A.busy = false;
        redraw();
        if (check) readSavedLoan(true);
    });
}

static void openOfflineLoan() { readSavedLoan(false); }

static void getLoan(const Book& book) {
    if (A.busy) return;
    A.busy = true;
    A.status = tr("Downloading the e-book…");
    redraw();
    using Opened = std::pair<biblo::json, std::string>;
    async<Opened>([book]() {
        Opened opened;
        opened.first = A.core->call("read_loan", {{"loanId", book.loanId}, {"account", book.ownerId}}, opened.second);
        return opened;
    }, [title = book.title](Opened opened) {
        A.status = std::move(opened.second);
        if (!opened.first.is_null()) showProtectedLoan(title, opened.first);
        A.busy = false;
        redraw();
    });
}

static std::string sampleBase(const Book& b) {
    std::string n = "Sample - " + b.title;
    for (auto& c : n)
        if (!(isalnum((unsigned char)c) || c == ' ' || c == '-' || (unsigned char)c >= 0x80)) c = '_';
    return n.substr(0, 120);
}

static bool sampleOnKindle(const Book& b) {
    std::string base = docsDir() + "/" + sampleBase(b);
    return fs::exists(base + ".azw3") || fs::exists(base + ".epub");
}

// Download the free sample (a plain EPUB), make it Kindle-readable with
// $BIBLO_CONVERT if there is one, and put it in the documents folder.
static void getSample(const Book& b) {
    A.sampleState[b.id] = "downloading";
    A.status.clear();
    redraw();
    Book copy = b;
    async<std::pair<std::string, std::string>>([copy]() -> std::pair<std::string, std::string> {
        std::string err;
        biblo::json r = A.core->call("sample", {{"id", copy.id}}, err);
        if (r.is_null()) return {"error", err};
        std::string epub = r.value("path", "");
        std::string base = sampleBase(copy);
        std::error_code ec;
        fs::create_directories(docsDir(), ec);
        if (const char* conv = getenv("BIBLO_CONVERT")) {
            std::string tmp = A.core->dataDir() + "/tmp", out = tmp + "/conv";
            fs::remove_all(out, ec);
            fs::create_directories(out, ec);
            std::string cmd = std::string(conv) + " --no-push --out-dir '" + out + "' '" + epub + "' >/dev/null 2>'" + tmp + "/convert.log'";
            if (std::system(cmd.c_str()) == 0)
                for (auto& f : fs::directory_iterator(out))
                    if (f.path().extension() == ".azw3") {
                        fs::rename(f.path(), docsDir() + "/" + base + ".azw3", ec);
                        if (!ec) return {"kindle", ""};
                    }
            return {"error", tr("Couldn't convert the sample for the Kindle (see convert.log)")};
        }
        std::string dest = docsDir() + "/" + base + ".epub";
        fs::copy_file(epub, dest, fs::copy_options::overwrite_existing, ec);
        if (ec) return {"error", trf("Couldn't save the sample: %1", {ec.message()})};
        return {"epub", dest};
    }, [id = b.id](std::pair<std::string, std::string> r) {
        if (r.first == "error") { A.sampleState.erase(id); A.status = r.second; }
        else {
            A.sampleState[id] = "done";
            A.status = r.first == "kindle" ? tr("The sample is in your Kindle library.")
                                            : tr("Sample saved as EPUB in documents/ (no Kindle converter installed).");
        }
        redraw();
    });
}

static void openEditions() { A.back.push_back(A.screen); go(Screen::Editions); }

static void drawTitle(cairo_t* cr) {
    header(cr, "", true, false);
    const Book& b = A.title;
    // Want to read: the heart, top right, like the Biblo app.
    if (A.core->loggedIn() && A.titleLoaded) {
        icon(cr, b.favorite ? Icon::HeartFilled : Icon::Heart, A.W - px(104), px(HEADER / 2 - 28), px(56), true);
        hit(A.W - px(150), 0, px(150), px(HEADER), doFavorite);
    }
    double x = px(MARGIN), bw = A.W - 2 * px(MARGIN);
    int pages = A.titleLoaded ? 2 : 1;
    A.page = std::min(A.page, pages - 1);
    std::vector<const Related*> rel;
    for (const auto& r : b.related)
        if (r.type == "AUTHOR" || r.type == "SERIES" || r.type == "RECOMMENDATION") rel.push_back(&r);

    if (A.page == 1) {
        // Page 2: the whole blurb, the details, editions and related lists.
        double y = contentTop() + px(30);
        y += text(cr, x, y, b.title, 40, true, 0, bw, 2) + px(24);
        if (!b.description.empty()) {
            y += text(cr, x, y, b.description, 30, false, 0.1, bw, 9) + px(30);
        }
        std::vector<std::pair<std::string, std::string>> facts;
        if (!b.publisher.empty()) facts.push_back({tr("Publisher"), b.publisher});
        if (!b.series.empty()) facts.push_back({tr("Series"), b.series});
        if (!b.shelfmark.empty()) facts.push_back({tr("Classification"), b.shelfmark});
        if (!b.audience.empty()) facts.push_back({tr("Audience"), b.audience});
        if (!b.language.empty()) facts.push_back({tr("Language"), b.language});
        if (!b.extent.empty()) facts.push_back({tr("Extent"), b.extent});
        for (const auto& [k, v] : facts) {
            text(cr, x, y + px(24), k, 30, true, 0, bw * 0.4, 1);
            double vw = std::min(bw * 0.58, textWidth(cr, v, 30, false));
            text(cr, x + bw - vw, y + px(24), v, 30, false, 0.25, vw, 1);
            y += px(84);
            rule(cr, x, y - px(2), bw, 0.88);
        }
        y += px(20);
        auto link = [&](const std::string& label, std::function<void()> fn) {
            if (y + px(92) > contentBottom()) return;
            text(cr, x, y + px(24), label, 32, false, 0, bw - px(80), 1);
            icon(cr, Icon::Next, x + bw - px(48), y + px(22), px(44));
            hit(x, y, bw, px(92), fn);
            y += px(92);
            rule(cr, x, y - px(2), bw, 0.88);
        };
        if (!b.records.empty()) link(trf("Editions (%1)", {(long long)b.records.size()}), openEditions);
        for (const Related* r : rel) {
            Related copy = *r;
            std::string label = r->type == "AUTHOR" ? trf("More by %1", {r->title})
                              : r->type == "SERIES" ? trf("Series: %1", {r->title}) : tr("Readers also borrowed");
            if (copy.type == "RECOMMENDATION") copy.title = tr("Readers also borrowed");
            link(label, [copy]() { openRelated(copy); });
        }
        pager(cr, pages);
        return;
    }

    // Page 1, like the Biblo app's title page: the cover big and centred, the
    // formats, where you stand, the actions, the facts, then the blurb.
    double y = contentTop() + px(30);
    // The cover takes what the rest leaves (up to 440), so nothing below it
    // ever runs into "More about this book".
    double need = px(28 + 94 + 68 + 12 + 176 + 80);  // gaps, chips, status, facts, the link
    {
        PangoLayout* l = layout(cr, b.title, 40, true, bw, 2, true);
        int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh); g_object_unref(l);
        need += lh + px(24 + 6 + 40);
        bool hasE = std::find(b.formats.begin(), b.formats.end(), "ebook") != b.formats.end();
        need += px(118);  // one row of buttons
        if (!b.loanId.empty()) need += px(36);
        need += px(170);  // a few lines of the blurb
        (void)hasE;
    }
    double ch = std::clamp(contentBottom() - y - need, px(260), px(440)), cw = ch * 2 / 3;
    if (auto it = A.covers.find(b.id); it != A.covers.end())
        cw = std::min(ch * 1.5, ch * gdk_pixbuf_get_width(it->second) / gdk_pixbuf_get_height(it->second));
    cover(cr, b, (A.W - cw) / 2, y, cw, ch);
    y += ch + px(24);
    y += text(cr, x, y, b.title, 40, true, 0, bw, 2, true) + px(6);
    if (!b.author.empty()) y += text(cr, x, y, b.author, 30, false, 0.35, bw, 1, true);
    y += px(28);

    // Formats as chips; the e-book, what this app borrows, is the chosen one.
    bool hasEbook = std::find(b.formats.begin(), b.formats.end(), "ebook") != b.formats.end();
    {
        double cx = x;
        auto fchip = [&](const std::string& label, bool on) {
            double w = textWidth(cr, label, 28, on) + px(56), h = px(64);
            roundRect(cr, cx + px(1.5), y + px(1.5), w - px(3), h - px(3), px(32));
            double g = on ? 0 : 0.6;
            cairo_set_source_rgb(cr, g, g, g);
            cairo_set_line_width(cr, on ? px(3) : px(2));
            cairo_stroke(cr);
            text(cr, cx + px(28), y + px(14), label, 28, on, on ? 0 : 0.4);
            cx += w + px(16);
        };
        for (const auto& fm : b.formats) {
            std::string label = fm == "ebook" ? tr("E-book") : fm == "audiobook" ? tr("Audiobook")
                              : fm == "podcast" ? tr("Podcast") : std::string();
            if (!label.empty()) fchip(label, fm == "ebook");
        }
        if (b.blue) fchip(tr("Always available"), false);
        if (cx > x) y += px(64 + 30);
    }

    if (!A.titleLoaded) {
        text(cr, x, y, tr("Loading…"), 30, false, 0.35);
        pager(cr, 1);
        return;
    }
    // Where you stand: the state on the left, the detail on the right.
    bool onLoan = !b.loanId.empty();
    bool reserved = !b.reservationId.empty();
    std::string state, sub;
    if (onLoan) {
        state = shared() && !b.ownerName.empty() ? trf("On loan to %1", {firstName(b.ownerName)}) : tr("On loan");
        sub = daysLeft(b.expires) <= 7 ? urgency(b.expires) : trf("Expires %1", {formatDate(b.expires)});
    } else if (reserved) {
        bool ready = b.status == "ready";
        state = ready ? tr("Ready to borrow")
                      : (shared() && !b.ownerName.empty() ? trf("Reserved by %1", {firstName(b.ownerName)}) : tr("Reserved"));
        sub = ready ? (b.readyUntil > 0 ? trf("Borrow it by %1", {formatDate(b.readyUntil)}) : tr("It's your turn"))
            : b.queuePosition > 0 ? trf("%1 ahead of you", {(long long)b.queuePosition})
            : b.expectedDate > 0 ? trf("Expected around %1", {formatDate(b.expectedDate)}) : std::string();
    } else if (b.external) {
        state = tr("Not offered in your municipality");
    } else if (!hasEbook) {
        state = tr("Not available as an ebook");
    } else if (b.availability == "available") {
        state = tr("Available to borrow");
        sub = b.blue ? tr("Doesn't count toward your loans") : tr("Uses one of your e-book loans");
    } else if (b.availability == "reservable") {
        state = tr("All copies are out");
        sub = tr("Reserve to join the queue");
    } else {
        state = tr("Can't be borrowed right now");
    }
    {
        double sw = std::min(bw, textWidth(cr, state, 32, true));
        text(cr, x, y, state, 32, true, 0, sw, 1);
        double room = bw - sw - px(30);
        if (!sub.empty() && room > px(120)) {
            double dw = std::min(room, textWidth(cr, sub, 30, false));
            text(cr, x + bw - dw, y + px(2), sub, 30, false, 0.35, dw, 1);
        }
        y += px(54);
        y += px(14);
    }

    // The actions, full width: the main one filled, then at most one more.
    struct Act { std::string label; std::function<void()> fn; bool enabled; };
    std::vector<Act> acts;
    Book copy = b;
    if (onLoan) {
        if (!A.core->mocked() && b.loanFormat == "ebook")
            acts.push_back({tr("Read"), [copy]() { getLoan(copy); }, !A.busy});
        if (b.renewable) acts.push_back({A.busy ? tr("Renewing…") : tr("Renew"), [copy]() { doRenew({copy}); }, !A.busy});
        // Biblo has no early return for digital loans; only the demo patrons can.
        if (A.core->mocked())
            acts.push_back({A.busy && !b.renewable ? tr("Returning…") : tr("Return"), [copy]() { doReturn(copy); }, !A.busy});
    } else if (reserved && b.status == "ready") {
        acts.push_back({A.busy ? tr("Borrowing…") : tr("Borrow"), [copy]() { doConvert(copy); }, !A.busy});
    } else if (!reserved && hasEbook && !b.external) {
        if (b.availability == "reservable") acts.push_back({A.busy ? tr("Reserving…") : tr("Reserve"), doReserve, !A.busy});
        else if (b.availability == "available") acts.push_back({A.busy ? tr("Borrowing…") : tr("Borrow"), doBorrow, !A.busy});
    }
    std::string st = A.sampleState.count(b.id) ? A.sampleState[b.id] : sampleOnKindle(b) ? "done" : "";
    if (hasEbook)
        acts.push_back({st == "downloading" ? tr("Downloading…") : st == "done" ? tr("Sample on your Kindle ✓") : tr("Read a sample"),
                        [copy]() { getSample(copy); }, !A.sampleState.count(b.id)});
    // One row: the main action filled, the second beside it (side by side
    // leaves room for the blurb on this page).
    size_t n = std::min<size_t>(2, acts.size());
    double bwid = n == 2 ? (bw - px(20)) / 2 : bw;
    for (size_t i = 0; i < n; ++i) {
        // The sample is never the main action, even when it is the only one.
        bool sample = hasEbook && i + 1 == acts.size();
        button(cr, x + i * (bwid + px(20)), y, bwid, px(100), acts[i].label, i == 0 && !sample, acts[i].fn, acts[i].enabled);
    }
    if (n) y += px(100 + 18);
    y += px(12);

    // Facts with icons, in equal columns between hairlines.
    std::string length;
    for (const auto& r : b.records)
        if (r.value("format", "") == "ebook" && !r.value("extent", "").empty()) { length = r.value("extent", ""); break; }
    if (length.empty()) length = b.extent;
    std::vector<std::pair<Icon, std::string>> facts;
    if (!b.year.empty()) facts.push_back({Icon::Calendar, b.year});
    if (!b.language.empty()) facts.push_back({Icon::Globe, b.language});
    if (!length.empty()) facts.push_back({Icon::Clock, length});
    if (!b.audience.empty()) facts.push_back({Icon::People, b.audience});
    if (!facts.empty()) {
        rule(cr, 0, y, A.W, 0.85);
        double colW = bw / facts.size();
        for (size_t i = 0; i < facts.size(); ++i) {
            double cx = x + i * colW;
            icon(cr, facts[i].first, cx + (colW - px(44)) / 2, y + px(22), px(44));
            text(cr, cx + px(6), y + px(76), facts[i].second, 26, false, 0.2, colW - px(12), 2, true);
        }
        y += px(150);
        rule(cr, 0, y, A.W, 0.85);
        y += px(26);
    }

    // The blurb in what is left, and the way to the rest.
    auto more = [&]() {
        double ly = contentBottom() - px(70);
        text(cr, x, ly + px(14), tr("More about this book"), 30, true, 0, bw - px(60), 1);
        icon(cr, Icon::Next, x + bw - px(44), ly + px(12), px(40));
        hit(0, ly, A.W, px(70), []() { A.page = 1; redraw(); });
        return ly;
    };
    double limit = more();
    if (!b.description.empty() && limit - y > px(80)) {
        text(cr, x, y, tr("About this book"), 30, true);
        y += px(48);
        int lines = std::max(1, (int)((limit - y - px(10)) / px(38)));
        text(cr, x, y, b.description, 28, false, 0.1, bw, lines);
    }
    if (!A.status.empty()) {
        double sy = contentBottom() - px(60);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, 0, sy - px(10), A.W, px(70));
        cairo_fill(cr);
        text(cr, x, sy, A.status, 28, true, 0, bw, 1);
    }
    pager(cr, pages);
}

static void drawAccount(cairo_t* cr) {
    header(cr, tr("Account"), false);
    if (!A.accountLoaded) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    const AccountInfo& a = A.account;
    bool many = shared();
    std::vector<Row> rows;
    if (a.feesOutstanding > 0)
        rows.push_back(banner(trf("Unpaid fees: %1", {kroner(a.feesOutstanding)}), tr("Pay at your library or in the Biblo app.")));
    auto addPerson = []() { A.addingPerson = true; A.back = {Screen::Account}; go(Screen::Login); };
    if (many) {
        // Everyone on this device; tap a name to switch, no PIN.
        rows.push_back(header_(tr("People on this Kindle")));
        for (const auto& p : A.people) {
            Person copy = p;
            rows.push_back(setting(p.name, p.active ? tr("Active") : tr("Switch  ›"), p.active ? std::function<void()>() : [copy]() {
                std::string e;
                A.core->switchTo(copy.id, e);
                loadPeople();
                A.accountLoaded = false;
                go(Screen::Account);
            }));
        }
        rows.push_back(setting(tr("Add another person"), "+", addPerson));
        rows.push_back(header_(possessive(a.name) + " " + tr("card")));
    } else {
        rows.push_back(header_(tr("Library card")));
        if (!a.name.empty()) rows.push_back(setting(tr("Name"), a.name));
    }
    rows.push_back(setting(tr("Card"), a.cardMasked));
    rows.push_back(setting(tr("Library"), a.libraryName));
    rows.push_back(header_(tr("Borrowing")));
    rows.push_back(setting(tr("E-book loans"), trf("%1 of %2", {(long long)a.ebookLoansUsed, (long long)a.ebookLoansMax}),
                           []() { A.back.clear(); A.showReservations = false; go(Screen::Loans); }));
    rows.push_back(setting(tr("Audiobook loans"), trf("%1 of %2", {(long long)a.audioLoansUsed, (long long)a.audioLoansMax})));
    rows.push_back(setting(tr("Always available"), trf("%1 of %2", {(long long)a.blueUsed, (long long)a.blueMax}), showHowLoansWork));
    rows.push_back(setting(tr("Reservations"), trf("%1 of %2", {(long long)a.reservations, (long long)a.maxReservations}),
                           []() { A.back.clear(); A.showReservations = true; go(Screen::Loans); }));
    rows.push_back(setting(tr("Want to read"), std::to_string(a.wantToRead)));
    rows.push_back(header_(tr("More")));
    rows.push_back(setting(tr("Messages"), a.unreadMessages > 0 ? trf("%1 new  ›", {(long long)a.unreadMessages}) : "", openMessages));
    rows.push_back(setting(tr("Settings"), "", openSettings));
    if (!many) rows.push_back(setting(tr("Add another person"), "+", addPerson));
    std::string id = a.id;
    rows.push_back(buttonRow(many ? trf("Sign out %1", {firstName(a.name)}) : tr("Sign out"), [id]() {
        A.core->logout(id);
        loadPeople();
        A.loans.clear(); A.loansLoaded = false; A.accountLoaded = false;
        go(A.core->loggedIn() ? Screen::Account : Screen::Login);
    }));
    if (A.core->mocked()) rows.push_back(note(tr("Demo accounts: sign-in and borrowing are simulated in this build.")));
    drawRows(cr, rows, contentTop() + px(10));
}

// A bottom sheet, like the Biblo app's: the page behind is cleared (header
// and tab bar stay, inert), the sheet sits on the tab bar with rounded top
// corners and a grab handle. A tap in the cleared space runs `dismiss`.
// Returns the y where the sheet's content starts.
static double sheet(cairo_t* cr, double h, std::function<void()> dismiss) {
    A.hits.clear();  // only the sheet is tappable while it is open
    double top = px(HEADER), bottom = A.H - px(NAV);
    h = std::min(h, bottom - top - px(40));
    double y = bottom - h, r = px(28);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, 0, top, A.W, bottom - top - px(2));
    cairo_fill(cr);
    cairo_new_path(cr);
    cairo_move_to(cr, 0, bottom);
    cairo_line_to(cr, 0, y + r);
    cairo_arc(cr, r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_line_to(cr, A.W - r, y);
    cairo_arc(cr, A.W - r, y + r, r, -M_PI / 2, 0);
    cairo_line_to(cr, A.W, bottom);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.6, 0.6, 0.6);
    roundRect(cr, (A.W - px(80)) / 2, y + px(20), px(80), px(8), px(4));
    cairo_fill(cr);
    if (dismiss) hit(0, top, A.W, y - top, [dismiss]() { dismiss(); redraw(); });
    return y + px(56);
}

// An explanation or a confirmation, as a sheet: title, text, buttons (first filled).
static void drawPanel(cairo_t* cr) {
    double w = A.W - 2 * px(MARGIN), x = px(MARGIN);
    PangoLayout* l = layout(cr, A.panel.body, 30, false, w, 30);
    int bw, bh;
    pango_layout_get_pixel_size(l, &bw, &bh);
    g_object_unref(l);
    double h = px(56 + 100) + bh + px(40) + A.panel.actions.size() * px(120) + px(30);
    // Tapping beside it is the last choice (Cancel, or OK when there is one).
    std::function<void()> last;
    if (!A.panel.actions.empty()) {
        auto fn = A.panel.actions.back().second;
        if (A.panel.actions.size() > 1 || !fn) last = [fn]() { A.panel.open = false; if (fn) fn(); };
    }
    double y = sheet(cr, h, last);
    y += text(cr, x, y, A.panel.title, 36, true, 0, w, 2, true) + px(28);
    y += text(cr, x, y, A.panel.body, 30, false, 0.15, w, 30) + px(40);
    for (size_t i = 0; i < A.panel.actions.size(); ++i) {
        auto fn = A.panel.actions[i].second;
        button(cr, x, y, w, px(100), A.panel.actions[i].first, i == 0,
               [fn]() { A.panel.open = false; if (fn) fn(); redraw(); });
        y += px(120);
    }
}

// "Borrow on whose card?", as a sheet: one row per person, then Cancel.
static void drawChooser(cairo_t* cr) {
    double w = A.W - 2 * px(MARGIN), x = px(MARGIN);
    double rowH = px(120);
    double h = px(56 + 130) + A.chooser.options.size() * rowH + px(150);
    double y = sheet(cr, h, []() { A.chooser.open = false; });
    std::string q = A.chooser.reserve ? trf("Reserve “%1” on whose card?", {A.title.title})
                                      : trf("Borrow “%1” on whose card?", {A.title.title});
    text(cr, x, y, q, 36, true, 0, w, 2, true);
    y += px(130);
    for (const auto& c : A.chooser.options) {
        rule(cr, x, y, w, 0.8);
        text(cr, x, y + px(22), c.person.name, 36, true, 0, w, 1);
        text(cr, x, y + px(70), c.detail, 28, false, 0.35, w, 1);
        std::string id = c.person.id;
        bool reserve = A.chooser.reserve;
        hit(x, y, w, rowH, [id, reserve]() { A.chooser.open = false; reserve ? reserveAs(id) : borrowAs(id); });
        y += rowH;
    }
    rule(cr, x, y, w, 0.8);
    button(cr, x, y + px(30), w, px(100), tr("Cancel"), false, []() { A.chooser.open = false; redraw(); });
}

static void doLogin();

static void drawLogin(cairo_t* cr) {
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    double y = px(200);
    y += text(cr, x, y, A.addingPerson ? tr("Add a person") : "Biblo", 72, true) + px(16);
    y += text(cr, x, y, A.addingPerson
                  ? tr("Sign in with another library card. Everyone stays signed in, and you switch between people on the Account page.")
                  : tr("Sign in with your library card to borrow ebooks from Danish public libraries."),
              32, false, 0.25, w, 3) + px(70);
    const char* labels[] = {"Library", "Card number or CPR", "PIN"};
    for (int i = 0; i < 3; ++i) {
        text(cr, x, y, tr(labels[i]), 30, true);
        y += px(54);
        roundRect(cr, x, y, w, px(100), px(14));
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_set_line_width(cr, px(3));
        cairo_stroke(cr);
        if (i == 0) {
            text(cr, x + px(30), y + px(28), A.libraryName.empty() ? tr("Choose your library") : A.libraryName, 34, false,
                 A.libraryName.empty() ? 0.45 : 0);
            icon(cr, Icon::Next, x + w - px(70), y + px(25), px(50));
            hit(x, y, w, px(100), []() { A.back.push_back(Screen::Login); go(Screen::Libraries); });
        } else {
            GtkWidget* e = i == 1 ? A.cardEntry : A.pinEntry;
            gtk_fixed_move(GTK_FIXED(A.fixed), e, (int)(x + px(28)), (int)(y + px(18)));
            gtk_widget_set_size_request(e, (int)(w - px(56)), (int)px(64));
        }
        y += px(140);
    }
    y += px(20);
    button(cr, x, y, w, px(110), A.loading ? tr("Signing in…") : tr("Sign in"), true, doLogin, !A.loading);
    y += px(150);
    if (!A.status.empty()) text(cr, x, y, A.status, 30, true, 0, w, 3);
    std::string note = A.core->mocked()
        ? tr("Demo build: sign-in is simulated, nothing is sent to the library.")
        : tr("Your card number and PIN go only to your library's login. The PIN is never stored.");
    text(cr, x, A.H - px(140), note, 26, false, 0.4, w, 2);
    if (!A.back.empty()) {
        icon(cr, Icon::Back, px(30), px(50), px(56), true);
        hit(0, 0, px(130), px(150), goBack);
    }
}

static void drawLibraries(cairo_t* cr) {
    header(cr, tr("Choose your library"), true);
    if (A.libraries.empty()) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    double y = contentTop();
    double rowH = px(110);
    int per = std::max(1, (int)((contentBottom() - y) / rowH));
    int pages = ((int)A.libraries.size() + per - 1) / per;
    A.page = std::min(A.page, pages - 1);
    std::string current = A.core->agencyId();
    for (int i = A.page * per; i < (int)A.libraries.size() && i < (A.page + 1) * per; ++i) {
        const Library& l = A.libraries[i];
        bool sel = l.id == current;
        text(cr, px(MARGIN), y + px(30), l.name, 34, sel, 0, A.W - 2 * px(MARGIN) - px(80), 1);
        if (sel) icon(cr, Icon::Check, A.W - px(MARGIN) - px(50), y + px(30), px(48), true);
        Library copy = l;
        hit(0, y, A.W, rowH, [copy]() {
            std::string err;
            if (A.core->setLibrary(copy.id, err)) { A.libraryName = copy.name; A.shelves.clear();
                for (bool& l : A.homeLoaded) l = false;
                goBack(); }
            else { A.status = err; redraw(); }
        });
        y += rowH;
        rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
    }
    pager(cr, pages);
}

// ---------------------------------------------------------------- more screens

static std::string shortDate(int64_t t) {
    int d = daysLeft(t);
    if (d == 0 && t <= time(nullptr)) return tr("Today");
    return formatDate(t);
}

static void drawMessages(cairo_t* cr) {
    header(cr, tr("Messages"), true);
    if (!A.messagesLoaded) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    if (A.messages.empty()) { centerMessage(cr, tr("No messages from your library.")); return; }
    double y = contentTop() + px(10), rowH = px(160);
    int per = std::max(1, (int)((contentBottom() - y) / rowH));
    int pages = ((int)A.messages.size() + per - 1) / per;
    A.page = std::min(A.page, pages - 1);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    for (int i = A.page * per; i < (int)A.messages.size() && i < (A.page + 1) * per; ++i) {
        const Message& m = A.messages[i];
        double tx = x + px(36);
        if (!m.seen) {
            cairo_set_source_rgb(cr, 0, 0, 0);
            cairo_new_sub_path(cr);
            cairo_arc(cr, x + px(10), y + px(48), px(10), 0, 2 * M_PI);
            cairo_fill(cr);
        }
        std::string date = shortDate(m.created);
        double dw = textWidth(cr, date, 26, false);
        text(cr, tx, y + px(28), m.title, 34, !m.seen, 0, w - px(36) - dw - px(30), 1);
        text(cr, x + w - dw, y + px(34), date, 26, false, 0.4);
        text(cr, tx, y + px(84), m.body, 28, false, 0.35, w - px(36), 1);
        Message copy = m;
        hit(0, y, A.W, rowH, [copy]() {
            A.message = copy;
            A.back.push_back(Screen::Messages);
            go(Screen::Message);
        });
        y += rowH;
        rule(cr, x, y - px(2), w, 0.85);
    }
    pager(cr, pages);
}

static void drawMessage(cairo_t* cr) {
    header(cr, tr("Message"), true);
    const Message& m = A.message;
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(40);
    y += text(cr, x, y, m.title, 44, true, 0, w, 3) + px(14);
    y += text(cr, x, y, formatDate(m.created), 28, false, 0.4) + px(40);
    y += text(cr, x, y, m.body, 32, false, 0.1, w, 18) + px(60);
    std::string id = m.id;
    button(cr, x, y, w, px(104), tr("Delete message"), false, [id]() {
        showPanel(tr("Delete this message?"), tr("It's removed from your messages on every device."), {
            {tr("Delete"), [id]() {
                std::string e;
                A.core->call("delete_messages", {{"ids", biblo::json::array({id})}}, e);
                A.messagesLoaded = false;
                A.accountLoaded = false;
                goBack();
                A.status = e;
            }},
            {tr("Cancel"), nullptr}});
    });
}

// A title's editions, with what the catalogue knows about each.
static void drawEditions(cairo_t* cr) {
    header(cr, trf("Editions (%1)", {(long long)A.title.records.size()}), true);
    const auto& recs = A.title.records;
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(10), rowH = px(250);
    int per = std::max(1, (int)((contentBottom() - y) / rowH));
    int pages = ((int)recs.size() + per - 1) / per;
    A.page = std::min(A.page, std::max(0, pages - 1));
    for (int i = A.page * per; i < (int)recs.size() && i < (A.page + 1) * per; ++i) {
        const auto& r = recs[i];
        auto get = [&](const char* k) { return r.contains(k) && r[k].is_string() ? r[k].get<std::string>() : std::string(); };
        std::string line1 = formatName(get("format"));
        if (!get("year").empty()) line1 += " · " + get("year");
        if (!get("publisher").empty()) line1 += " · " + get("publisher");
        std::string line2;
        auto add = [&](const std::string& t) { if (!t.empty()) line2 += (line2.empty() ? "" : " · ") + t; };
        if (r.contains("pages") && r["pages"].is_number()) add(trf("%1 pages", {(long long)r["pages"].get<int>()}));
        add(get("extent"));
        add(get("language"));
        if (!get("edition").empty()) add(trf("Edition %1", {get("edition")}));
        if (!get("isbn").empty()) add(trf("ISBN %1", {get("isbn")}));
        std::string people;
        if (r.contains("contributors"))
            for (const auto& c : r["contributors"]) if (c.is_string()) people += (people.empty() ? "" : ", ") + c.get<std::string>();
        double ty = y + px(24);
        ty += text(cr, x, ty, line1, 34, true, 0, w, 1) + px(8);
        ty += text(cr, x, ty, get("title"), 30, false, 0.15, w, 1) + px(8);
        if (!line2.empty()) ty += text(cr, x, ty, line2, 28, false, 0.35, w, 2) + px(6);
        if (!people.empty()) text(cr, x, ty, people, 28, false, 0.35, w, 1);
        y += rowH;
        rule(cr, x, y - px(2), w, 0.85);
    }
    pager(cr, pages);
}

static void editContact(const std::string& kind) {
    A.editKind = kind;
    const AccountInfo& a = A.account;
    A.editNotify = kind == "email" ? (a.hasEmail ? a.emailNotify : true) : (a.hasPhone ? a.phoneNotify : true);
    gtk_entry_set_text(GTK_ENTRY(A.editEntry), (kind == "email" ? a.email : a.phone).c_str());
    A.back.push_back(Screen::Settings);
    go(Screen::EditContact);
}

static void toggleNotify(const std::string& kind, bool on) {
    std::string e;
    biblo::json r = A.core->call("update_contact", {{kind == "email" ? "emailNotify" : "phoneNotify", on}}, e);
    if (r.is_null()) { A.status = e; redraw(); return; }
    std::string ae;
    A.account = A.core->account(ae);
    A.status = tr("Your changes are saved.");
    redraw();
}

static void confirmChangeLibrary() {
    showPanel(tr("Change library?"),
              tr("Your library decides what you can borrow. Changing it signs everyone on this Kindle out; sign in again with a card from the new library."),
              {{tr("Change library"), []() {
                    for (const auto& p : A.core->people()) A.core->logout(p.id);
                    loadPeople();
                    A.loansLoaded = false; A.accountLoaded = false;
                    A.back = {Screen::Login};
                    go(Screen::Libraries);
                }},
               {tr("Cancel"), nullptr}});
}

// Automatic (follows the Kindle) -> Dansk -> English -> Automatic.
static void cycleLanguage() {
    std::string c = i18n::choice();
    i18n::setChoice(c == "auto" ? "da" : c == "da" ? "en" : "auto");
    redraw();
}

static std::string languageLabel() {
    std::string current = i18n::danish() ? "Dansk" : "English";
    if (i18n::forcedByEnv() || i18n::choice() != "auto") return current;
    return trf("Automatic (%1)", {current});
}

static void drawSettings(cairo_t* cr) {
    header(cr, tr("Settings"), true);
    if (!A.accountLoaded) { centerMessage(cr, A.loading ? tr("Loading…") : A.status); return; }
    const AccountInfo& a = A.account;
    std::vector<Row> rows;
    rows.push_back(header_(tr("My details")));
    rows.push_back(setting(tr("Email"), a.hasEmail ? a.email : tr("Add  ›"), []() { editContact("email"); }));
    if (a.hasEmail) rows.push_back(setting(tr("Email reminders"), a.emailNotify ? tr("On") : tr("Off"), [on = a.emailNotify]() { toggleNotify("email", !on); },
                                           tr("When a reservation is ready or a loan is ending")));
    rows.push_back(setting(tr("Phone"), a.hasPhone ? a.phone : tr("Add  ›"), []() { editContact("phone"); }));
    if (a.hasPhone) rows.push_back(setting(tr("SMS reminders"), a.phoneNotify ? tr("On") : tr("Off"), [on = a.phoneNotify]() { toggleNotify("phone", !on); }));
    rows.push_back(header_(tr("Security")));
    rows.push_back(setting(tr("Change PIN"), "", []() { A.back.push_back(Screen::Settings); go(Screen::ChangePin); }));
    rows.push_back(header_(tr("This device")));
    rows.push_back(setting(tr("Change library"), a.libraryName, confirmChangeLibrary));
    rows.push_back(setting(tr("Language"), languageLabel(), i18n::forcedByEnv() ? std::function<void()>() : cycleLanguage));
    rows.push_back(setting(tr("Help and support"), "", []() { A.back.push_back(Screen::Settings); go(Screen::Help); }));
    rows.push_back(header_(tr("About")));
    rows.push_back(setting("Biblo for Kindle", std::string("0.3 · libbiblo ") + biblo::version()));
    if (!A.status.empty()) rows.push_back(note(A.status));
    drawRows(cr, rows, contentTop() + px(10));
}

static void formField(cairo_t* cr, double x, double& y, double w, const std::string& label, GtkWidget* entry) {
    text(cr, x, y, label, 30, true);
    y += px(54);
    roundRect(cr, x, y, w, px(100), px(14));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    gtk_fixed_move(GTK_FIXED(A.fixed), entry, (int)(x + px(28)), (int)(y + px(18)));
    gtk_widget_set_size_request(entry, (int)(w - px(56)), (int)px(64));
    y += px(140);
}

static void saveContact() {
    std::string v = gtk_entry_get_text(GTK_ENTRY(A.editEntry));
    bool email = A.editKind == "email";
    if (email && v.find('@') == std::string::npos) { A.status = tr("Enter a valid email address."); redraw(); return; }
    if (!email) {
        int digits = 0;
        for (char c : v) { if (isdigit((unsigned char)c)) ++digits; else if (c != '+' && c != ' ') digits = -100; }
        if (digits < 8) { A.status = tr("Enter a valid phone number."); redraw(); return; }
    }
    std::string e;
    biblo::json r = A.core->call("update_contact", {{A.editKind, v}, {email ? "emailNotify" : "phoneNotify", A.editNotify}}, e);
    if (r.is_null()) { A.status = e; redraw(); return; }
    std::string ae;
    A.account = A.core->account(ae);
    goBack();
    A.status = tr("Your changes are saved.");
    redraw();
}

static void drawEditContact(cairo_t* cr) {
    bool email = A.editKind == "email";
    header(cr, email ? tr("Email") : tr("Phone number"), true);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(50);
    y += text(cr, x, y, email ? tr("Your library uses it to remind you when a reservation is ready or a loan is ending.")
                              : tr("Your library can text you when a reservation is ready or a loan is ending."),
              30, false, 0.3, w, 3) + px(40);
    formField(cr, x, y, w, email ? tr("Email address") : tr("Phone number"), A.editEntry);
    text(cr, x, y + px(30), email ? tr("Send reminders by email") : tr("Send reminders by SMS"), 34, true);
    std::string v = A.editNotify ? tr("On") : tr("Off");
    text(cr, x + w - textWidth(cr, v, 32, false), y + px(32), v, 32, false, 0.2);
    hit(0, y, A.W, px(104), []() { A.editNotify = !A.editNotify; redraw(); });
    y += px(104);
    rule(cr, x, y - px(2), w, 0.85);
    y += px(40);
    button(cr, x, y, w, px(104), tr("Save"), true, saveContact);
    y += px(130);
    bool exists = email ? A.account.hasEmail : A.account.hasPhone;
    if (exists) {
        button(cr, x, y, w, px(104), email ? tr("Remove email") : tr("Remove phone number"), false, [email]() {
            showPanel(email ? tr("Remove your email?") : tr("Remove your phone number?"),
                      email ? tr("You'll no longer get reminders by email, for example when a reservation is ready.")
                            : tr("You'll no longer get reminders by SMS, for example when a reservation is ready."),
                      {{tr("Remove"), [email]() {
                            std::string e;
                            A.core->call("update_contact", {{email ? "email" : "phone", ""}}, e);
                            std::string ae;
                            A.account = A.core->account(ae);
                            goBack();
                            A.status = e.empty() ? (email ? tr("Your email is removed.") : tr("Your phone number is removed.")) : e;
                        }},
                       {tr("Cancel"), nullptr}});
        });
        y += px(130);
    }
    if (!A.status.empty()) text(cr, x, y, A.status, 30, true, 0, w, 2);
}

static void savePin() {
    std::string oldPin = gtk_entry_get_text(GTK_ENTRY(A.pinOldEntry));
    std::string a = gtk_entry_get_text(GTK_ENTRY(A.pinNewEntry)), b = gtk_entry_get_text(GTK_ENTRY(A.pinNew2Entry));
    auto digits = [](const std::string& p) { return !p.empty() && p.find_first_not_of("0123456789") == std::string::npos; };
    int min = A.account.pinLength > 0 ? A.account.pinLength : 4;
    if (oldPin.empty()) { A.status = tr("Enter your current PIN."); redraw(); return; }
    if (!digits(a) || (int)a.size() < min || a.size() > 16) {
        A.status = trf("The new PIN must be %1 to 16 digits.", {(long long)min}); redraw(); return;
    }
    if (a != b) { A.status = tr("The new PINs aren't the same."); redraw(); return; }
    std::string e, code;
    biblo::json r = A.core->call("change_pin", {{"old", oldPin}, {"new", a}}, e, &code);
    for (GtkWidget* w : {A.pinOldEntry, A.pinNewEntry, A.pinNew2Entry}) gtk_entry_set_text(GTK_ENTRY(w), "");
    if (r.is_null()) { A.status = code == "wrong_credentials" ? tr("Wrong current PIN.") : e; redraw(); return; }
    goBack();
    A.status = tr("Your PIN is saved. Use it next time you sign in.");
    redraw();
}

static void drawChangePin(cairo_t* cr) {
    header(cr, tr("Change PIN"), true);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(50);
    int min = A.account.pinLength > 0 ? A.account.pinLength : 4;
    y += text(cr, x, y, trf("The PIN you sign in with at %1. It must be %2 to 16 digits.",
                            {A.account.libraryName.empty() ? tr("your library") : A.account.libraryName, std::to_string(min)}),
              30, false, 0.3, w, 3) + px(40);
    formField(cr, x, y, w, tr("Current PIN"), A.pinOldEntry);
    formField(cr, x, y, w, tr("New PIN"), A.pinNewEntry);
    formField(cr, x, y, w, tr("Repeat new PIN"), A.pinNew2Entry);
    button(cr, x, y, w, px(104), tr("Save PIN"), true, savePin);
    y += px(140);
    if (!A.status.empty()) text(cr, x, y, A.status, 30, true, 0, w, 2);
}

static void drawHelp(cairo_t* cr) {
    header(cr, tr("Help and support"), true);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(50);
    // libbiblo's help text is English; the known sentences have Danish versions.
    std::string title = tr(A.help.value("title", "Help with Biblo").c_str());
    y += text(cr, x, y, title, 44, true, 0, w, 2) + px(24);
    y += text(cr, x, y, tr(A.help.value("text", "").c_str()), 32, false, 0.15, w, 6) + px(40);
    auto block = [&](const std::string& label, const std::string& value) {
        if (value.empty()) return;
        text(cr, x, y, label, 30, true);
        y += px(50);
        y += text(cr, x, y, value, 28, false, 0.3, w, 3) + px(36);
    };
    block(tr("Contact support (open on a phone or computer)"), A.help.value("url", ""));
    block(tr("Service status"), A.help.value("status", ""));
    text(cr, x, y + px(20), tr("This Kindle app isn't made by Det Digitale Folkebibliotek; for problems with the app itself, "
                               "the support desk may not be able to help."), 26, false, 0.45, w, 3);
}

// ---------------------------------------------------------------- navigation

static void hideEntries() {
    gtk_widget_hide(A.searchEntry);
    gtk_widget_hide(A.cardEntry);
    gtk_widget_hide(A.pinEntry);
    for (GtkWidget* w : {A.editEntry, A.pinOldEntry, A.pinNewEntry, A.pinNew2Entry}) gtk_widget_hide(w);
}

struct LoansData {
    std::vector<Book> loans, reservations;
    AccountInfo account;
    bool haveAccount = false;
    std::string err;
};

static void loadLoans() {
    A.loading = true;
    async<LoansData>(
        []() {
            LoansData d;
            d.loans = A.core->loans(d.err);
            d.reservations = A.core->reservations(d.err);
            std::string ae;
            d.account = A.core->account(ae);  // for the quota strip and the fees banner
            d.haveAccount = ae.empty();
            return d;
        },
        [](LoansData d) {
            A.loading = false;
            A.loans = d.loans;
            A.reservations = d.reservations;
            if (d.haveAccount) { A.account = d.account; A.accountLoaded = true; }
            A.status = d.err;
            A.loansLoaded = d.err.empty();
            redraw();
        });
}

// Loads the Home tab that is showing, once.
static void loadHomeSection() {
    int i = homeIndex();
    if (A.homeLoaded[i] && !(i == 0 && A.shelves.empty())) return;
    A.loading = true;
    A.status.clear();
    if (i == 2) {
        async<std::pair<std::vector<std::pair<std::string, std::string>>, std::string>>(
            []() { std::string e; auto c = A.core->categories(e); return std::make_pair(c, e); },
            [](auto r) { A.loading = false; A.categories = r.first; A.status = r.second; A.homeLoaded[2] = true; redraw(); });
        return;
    }
    async<std::pair<std::vector<Shelf>, std::string>>(
        [i]() { std::string e; auto s2 = i == 1 ? A.core->alwaysAvailable(e) : A.core->frontPage(e); return std::make_pair(s2, e); },
        [i](auto r) {
            A.loading = false;
            (i == 1 ? A.alwaysShelves : A.shelves) = r.first;
            A.status = r.second;
            A.homeLoaded[i] = true;
            redraw();
        });
}

static void go(Screen s) {
    // Browsing works signed out (the API allows it); loans and account need a card.
    bool needsCard = s == Screen::Loans || s == Screen::Account || s == Screen::Messages || s == Screen::Settings ||
                     s == Screen::EditContact || s == Screen::ChangePin;
    if (needsCard && !A.core->loggedIn()) s = Screen::Login;
    if (s == Screen::Loans) refreshOfflineLoanAvailable();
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
        if (A.libraries.empty()) {
            A.loading = true;
            async<std::pair<std::vector<Library>, std::string>>(
                []() { std::string e; auto l = A.core->libraries(e); return std::make_pair(l, e); },
                [](auto r) { A.loading = false; A.libraries = r.first; A.status = r.second; redraw(); });
        }
        break;
    case Screen::Search:
        gtk_widget_show(A.searchEntry);
        gtk_widget_grab_focus(A.searchEntry);
        loadRecent();
        break;
    case Screen::Filters:
        if (!A.facetsLoaded) {
            std::string q = A.query;
            async<biblo::json>([q]() { std::string e; return A.core->call("facets", {{"query", q}}, e); },
                               [](biblo::json f) { A.facets = f.is_array() ? f : biblo::json::array(); A.facetsLoaded = true; redraw(); });
        }
        break;
    case Screen::Messages:
        A.loading = true;
        async<std::pair<std::vector<Message>, std::string>>(
            []() { std::string e; auto m = A.core->messages(e); return std::make_pair(m, e); },
            [](auto r) { A.loading = false; A.messages = r.first; A.status = r.second; A.messagesLoaded = r.second.empty(); redraw(); });
        break;
    case Screen::Message:
        if (!A.message.seen) {
            std::string id = A.message.id;
            A.message.seen = true;
            A.accountLoaded = false;
            async<std::string>([id]() { std::string e; A.core->call("message_seen", {{"id", id}}, e); return e; },
                               [](std::string) {});
        }
        break;
    case Screen::Editions:
        break;
    case Screen::Settings:
        if (!A.accountLoaded) {
            A.loading = true;
            async<std::pair<AccountInfo, std::string>>(
                []() { std::string e; auto a = A.core->account(e); return std::make_pair(a, e); },
                [](auto r) { A.loading = false; A.account = r.first; A.accountLoaded = r.second.empty(); A.status = r.second; redraw(); });
        }
        break;
    case Screen::EditContact:
        gtk_widget_show(A.editEntry);
        gtk_widget_grab_focus(A.editEntry);
        break;
    case Screen::ChangePin:
        for (GtkWidget* w : {A.pinOldEntry, A.pinNewEntry, A.pinNew2Entry}) gtk_widget_show(w);
        gtk_widget_grab_focus(A.pinOldEntry);
        break;
    case Screen::Help:
        async<biblo::json>([]() { std::string e; return A.core->call("help", biblo::json::object(), e); },
                           [](biblo::json h) { if (h.is_object()) A.help = h; redraw(); });
        break;
    case Screen::Home:
        loadHomeSection();
        break;
    case Screen::Category:
        if (!A.categoryLoaded) {
            A.loading = true;
            std::string id = A.categoryId;
            async<std::pair<std::vector<Shelf>, std::string>>(
                [id]() { std::string e; auto s2 = A.core->category(id, e); return std::make_pair(s2, e); },
                [](auto r) { A.loading = false; A.categoryShelves = r.first; A.status = r.second; A.categoryLoaded = true; redraw(); });
        }
        break;
    case Screen::Shelf:
        break;
    case Screen::Loans:
        loadPeople();
        loadLoans();
        break;
    case Screen::Title: {
        std::string id = A.title.id;
        async<std::pair<std::optional<Book>, std::string>>(
            [id]() { std::string e; auto b = A.core->work(id, e); return std::make_pair(b, e); },
            [](auto r) {
                if (r.first) {
                    Book keep = A.title;
                    A.title = *r.first;
                    if (A.title.coverUrl.empty()) A.title.coverUrl = keep.coverUrl;
                }
                A.titleLoaded = true;
                A.status = r.second;
                redraw();
            });
        break;
    }
    case Screen::Account:
        loadPeople();
        A.loading = true;
        async<std::pair<AccountInfo, std::string>>(
            []() { std::string e; auto a = A.core->account(e); return std::make_pair(a, e); },
            [](auto r) { A.loading = false; A.account = r.first; A.accountLoaded = r.second.empty(); A.status = r.second; redraw(); });
        break;
    }
    redraw();
}

static void doLogin() {
    std::string card = gtk_entry_get_text(GTK_ENTRY(A.cardEntry));
    std::string pin = gtk_entry_get_text(GTK_ENTRY(A.pinEntry));
    if (A.core->agencyId().empty()) { A.status = tr("Choose your library first."); redraw(); return; }
    if (card.empty() || pin.empty()) { A.status = tr("Enter your card number and PIN."); redraw(); return; }
    A.loading = true;
    A.status.clear();
    redraw();
    async<std::string>([card, pin]() { std::string e; A.core->login(card, pin, e); return e; },
                       [](std::string err) {
                           A.loading = false;
                           gtk_entry_set_text(GTK_ENTRY(A.pinEntry), "");
                           if (!err.empty()) { A.status = err; redraw(); return; }
                           loadPeople();
                           if (A.addingPerson) { A.addingPerson = false; A.back.clear(); A.accountLoaded = false; go(Screen::Account); return; }
                           if (!A.back.empty() && A.back.back() == Screen::Title) { A.back.pop_back(); go(Screen::Title); }
                           else { A.back.clear(); go(Screen::Loans); }
                       });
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
    fd << FONT << " " << (int)std::lround(px(34)) << "px";
    PangoFontDescription* d = pango_font_description_from_string(fd.str().c_str());
    gtk_widget_modify_font(e, d);
    pango_font_description_free(d);
    GdkColor white = {0, 0xffff, 0xffff, 0xffff};
    gtk_widget_modify_base(e, GTK_STATE_NORMAL, &white);
    gtk_fixed_put(GTK_FIXED(A.fixed), e, 0, 0);
    return e;
}

// ---------------------------------------------------------------- screenshot runner

struct Shot { std::string dir; std::vector<std::string> steps; size_t i = 0; int quiet = 0; bool started = false; };
static Shot SHOT;

// Steps:
//   home | search=<q> | loans | reservations | account | login | libraries
//   page=<n>            go to page n of the current list
//   shelf=<n>           "See all" of the n-th front-page shelf
//   title=<id|loanN|resultN|shelfN:M>
//   signin              sign in (mock) with a demo card
//   borrow | reserve | return | favorite   on the open title
//   related=<n>         open the n-th related list of the open title
//   wait                take another shot without doing anything
static void runStep(const std::string& st) {
    auto eq = st.find('=');
    std::string k = st.substr(0, eq), v = eq == std::string::npos ? "" : st.substr(eq + 1);
    if (k == "home") { A.back.clear(); go(Screen::Home); }
    else if (k == "loans") { A.back.clear(); A.showReservations = false; go(Screen::Loans); }
    else if (k == "reservations") { A.back.clear(); A.showReservations = true; go(Screen::Loans); }
    else if (k == "account") { A.back.clear(); go(Screen::Account); }
    else if (k == "login") { A.back.clear(); go(Screen::Login); }
    else if (k == "libraries") { A.back = {Screen::Login}; go(Screen::Libraries); }
    else if (k == "signin") {
        std::string e;
        A.core->login("0101231234", "1234", e);
        if (!e.empty()) g_printerr("signin: %s\n", e.c_str());
        loadPeople();
        redraw();
    }
    else if (k == "shared") {  // a household of two, the first active
        std::string e;
        A.core->login("0101231234", "1234", e);
        A.core->login("1503085678", "1234", e);
        A.core->login("0101231234", "1234", e);  // the same card again switches back
        loadPeople();
        redraw();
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
        if (n >= 1 && n <= A.shelves.size()) { A.shelf = A.shelves[n - 1]; go(Screen::Shelf); }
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
    else if (k == "reserve") doReserve();
    else if (k == "return") doReturn(A.title);
    else if (k == "favorite") doFavorite();
    else if (k == "lang") { i18n::setChoice(v.empty() ? "auto" : v); redraw(); }
    else if (k == "searchhome") { A.back.clear(); A.query.clear(); A.results.clear(); A.status.clear(); go(Screen::Search); }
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
    else if (k == "sample") getSample(A.title);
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
        std::vector<Related> rel;
        for (const auto& r : A.title.related)
            if (r.type == "AUTHOR" || r.type == "SERIES" || r.type == "RECOMMENDATION") rel.push_back(r);
        if (n >= 1 && n <= rel.size()) openRelated(rel[n - 1]);
    }
}

static std::string stepFile(std::string st) {
    for (auto& c : st) if (!isalnum((unsigned char)c) && c != '-') c = '_';
    return st.substr(0, 40);
}

static gboolean shotTick(gpointer) {
    if (!SHOT.started) {
        SHOT.started = true;
        runStep(SHOT.steps[0]);
        return TRUE;
    }
    if (g_pending > 0) { SHOT.quiet = 0; return TRUE; }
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
    runStep(SHOT.steps[SHOT.i]);
    return TRUE;
}

// ---------------------------------------------------------------- main

// Fixtures: $BIBLO_MOCK_DIR, else <exe>/../share/biblo/mock (installed), else
// the source tree's lib/mock (a build in kindle/build).
static std::string defaultMockDir() {
    if (const char* d = getenv("BIBLO_MOCK_DIR")) return d;
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n > 0) {
        buf[n] = 0;
        fs::path exe = fs::path(buf).parent_path();
        for (auto p : {exe / "../share/biblo/mock", exe / "../../lib/mock"})
            if (fs::exists(p / "account.json")) return fs::canonical(p).string();
    }
    return "";
}

int main(int argc, char** argv) {
    gtk_init(&argc, &argv);
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--size" && i + 1 < argc) sscanf(argv[++i], "%dx%d", &A.W, &A.H);
        else if (a == "--shot" && i + 1 < argc) SHOT.dir = argv[++i];
        else if (a == "--steps" && i + 1 < argc) {
            std::stringstream ss(argv[++i]);
            std::string st;
            while (std::getline(ss, st, ',')) SHOT.steps.push_back(st);
        }
    }
    A.s = A.W / 1236.0;

    const char* dd = getenv("BIBLO_DATA");
    const char* home = getenv("HOME");
    std::string dataDir = dd ? dd : std::string(home ? home : ".") + "/.local/share/biblo-kindle";
    // Live by default. BIBLO_MOCK=account gives demo patrons over the live
    // catalogue, =all is fully offline; "live" or empty means live.
    std::string mock = getenv("BIBLO_MOCK") ? getenv("BIBLO_MOCK") : "";
    if (mock == "live") mock.clear();
    const char* agency = getenv("BIBLO_AGENCY");
    static Core core(dataDir, mock, defaultMockDir(), agency ? agency : "");
    A.core = &core;
    refreshOfflineLoanAvailable();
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

    gtk_widget_show_all(A.window);
    loadPeople();
    loadPrefs();
    // The library's name for the sign-in screen.
    if (!core.agencyId().empty()) {
        std::string id = core.agencyId();
        async<std::string>([id]() {
            std::string e;
            for (auto& l : A.core->libraries(e)) if (l.id == id) return l.name;
            return std::string();
        }, [](std::string name) { A.libraryName = name; redraw(); });
    }
    go(core.agencyId().empty() ? Screen::Login : Screen::Home);
    if (!SHOT.dir.empty() && !SHOT.steps.empty()) {
        fs::create_directories(SHOT.dir);
        g_timeout_add(250, shotTick, nullptr);
    }
    gtk_main();
    return 0;
}
