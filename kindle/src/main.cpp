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
// or "" for live), BIBLO_MOCK_DIR (fixtures), BIBLO_AGENCY (library id).
#include "core.h"

#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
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

enum class Screen { Login, Libraries, Home, Shelf, Search, Loans, Title, Account };

struct App {
    Core* core = nullptr;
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
    Shelf shelf;                // "See all" of one shelf, or a related list
    std::vector<Book> loans, reservations;
    bool loansLoaded = false;
    bool showReservations = false;
    std::vector<Book> results;
    int resultsTotal = 0;
    std::string query;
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

enum class Icon { Home, Search, Book, Person, Back, Menu, Check, Prev, Next };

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

// ---------------------------------------------------------------- chrome

static const double HEADER = 150, NAV = 150, PAGER = 96, MARGIN = 60;

static void goBack() {
    Screen prev = A.back.empty() ? Screen::Home : A.back.back();
    if (!A.back.empty()) A.back.pop_back();
    go(prev);
}

static void header(cairo_t* cr, const std::string& title, bool canGoBack) {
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
    icon(cr, Icon::Menu, A.W - px(100), px(HEADER / 2 - 26), px(52));
    rule(cr, 0, px(HEADER) - px(2), A.W, 0.8);
}

// The tab a pushed screen belongs to, for the nav bar highlight.
static Screen rootTab() {
    if (A.screen == Screen::Title || A.screen == Screen::Shelf)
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
        double lw = textWidth(cr, tabs[i].label, 28, sel);
        text(cr, cx - lw / 2, y + px(88), tabs[i].label, 28, sel);
        Screen target = tabs[i].sc;
        hit(tw * i, y, tw, px(NAV), [target]() { A.back.clear(); go(target); });
    }
}

// "‹  Page 1 of 3  ›" just above the tab bar, as in the Kindle library.
static void pager(cairo_t* cr, int pages) {
    if (pages <= 1) return;
    double y = A.H - px(NAV) - px(PAGER);
    std::string label = "Page " + std::to_string(A.page + 1) + " of " + std::to_string(pages);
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
    if (f == "ebook") return "Ebook";
    if (f == "audiobook") return "Audiobook";
    if (f == "podcast") return "Podcast";
    return "Other";
}

static std::string formatList(const Book& b) {
    std::string out;
    for (const auto& f : b.formats) out += (out.empty() ? "" : " · ") + formatName(f);
    return out;
}

// A list row in the Kindle library's list view: cover, title, author, detail lines.
static double bookRow(cairo_t* cr, const Book& b, double y, const std::string& detail,
                      const std::string& action, std::function<void()> onAction) {
    double rowH = px(270), cw = px(150), ch = px(225);
    double x = px(MARGIN);
    cover(cr, b, x, y + (rowH - ch) / 2, cw, ch);
    double tx = x + cw + px(40);
    double btnW = action.empty() ? 0 : px(240);
    double tw = A.W - tx - px(MARGIN) - (btnW ? btnW + px(30) : 0);
    double ty = y + px(28);
    ty += text(cr, tx, ty, b.title, 38, true, 0, tw, 2) + px(6);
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

static int rowsPerPage(double top) { return std::max(1, (int)((contentBottom() - top) / px(272))); }

// Rows of books, paged.
static void bookList(cairo_t* cr, const std::vector<Book>& list, double y,
                     std::function<std::string(const Book&)> detail) {
    int per = rowsPerPage(y);
    int pages = ((int)list.size() + per - 1) / per;
    A.page = std::min(A.page, std::max(0, pages - 1));
    for (int i = A.page * per; i < (int)list.size() && i < (A.page + 1) * per; ++i)
        y += bookRow(cr, list[i], y, detail(list[i]), "", nullptr);
    pager(cr, pages);
}

static std::string searchDetail(const Book& b) {
    std::string d = b.year;
    std::string f = formatList(b);
    if (!f.empty()) d += (d.empty() ? "" : " · ") + f;
    if (b.blue) d += " · Always available";
    return d;
}

static void drawHome(cairo_t* cr) {
    header(cr, "Biblo", false);
    if (A.shelves.empty()) { centerMessage(cr, A.loading ? "Loading…" : A.status); return; }
    double top = contentTop() + px(30);
    double coverW = px(196), coverH = px(290), gap = (A.W - 2 * px(MARGIN) - 5 * coverW) / 4;
    double shelfH = px(60) + coverH + px(40);
    int perPage = std::max(1, (int)((contentBottom() - top) / shelfH));
    int pages = ((int)A.shelves.size() + perPage - 1) / perPage;
    A.page = std::min(A.page, pages - 1);
    double y = top;
    for (int i = A.page * perPage; i < (int)A.shelves.size() && i < (A.page + 1) * perPage; ++i) {
        const Shelf& sh = A.shelves[i];
        text(cr, px(MARGIN), y, sh.title, 38, true, 0, A.W - px(MARGIN) - px(260), 1);
        std::string more = "See all (" + std::to_string(sh.items.size()) + ")";
        double mw = textWidth(cr, more, 28, false);
        text(cr, A.W - px(MARGIN) - mw, y + px(8), more, 28, false, 0.35);
        Shelf copy = sh;
        hit(A.W - px(MARGIN) - mw - px(20), y - px(10), mw + px(40), px(60), [copy]() { openShelf(copy); });
        y += px(60);
        for (int k = 0; k < 5 && k < (int)sh.items.size(); ++k) {
            double x = px(MARGIN) + k * (coverW + gap);
            cover(cr, sh.items[k], x, y, coverW, coverH);
            Book b = sh.items[k];
            hit(x, y, coverW, coverH, [b]() { openTitle(b); });
        }
        y += coverH + px(40);
    }
    pager(cr, pages);
}

static void drawShelf(cairo_t* cr) {
    header(cr, A.shelf.title, true);
    if (A.shelf.items.empty()) { centerMessage(cr, A.loading ? "Loading…" : (A.status.empty() ? "Nothing here." : A.status)); return; }
    bookList(cr, A.shelf.items, contentTop() + px(10), searchDetail);
}

static void doReturn(const Book& b);

static void drawLoans(cairo_t* cr) {
    header(cr, "My Loans", false);
    if (!A.loansLoaded) { centerMessage(cr, A.loading ? "Loading…" : A.status); return; }
    // Library-style filter tabs.
    double y = contentTop() + px(24);
    std::string t1 = "Loans (" + std::to_string(A.loans.size()) + ")";
    std::string t2 = "Reservations (" + std::to_string(A.reservations.size()) + ")";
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
    y += px(80);
    rule(cr, 0, y, A.W, 0.85);
    const auto& list = A.showReservations ? A.reservations : A.loans;
    if (list.empty()) {
        centerMessage(cr, A.showReservations ? "No reservations." : "No loans right now.\nBorrow a book from Home or Search.");
        return;
    }
    int per = rowsPerPage(y);
    int pages = ((int)list.size() + per - 1) / per;
    A.page = std::min(A.page, pages - 1);
    for (int i = A.page * per; i < (int)list.size() && i < (A.page + 1) * per; ++i) {
        const Book& b = list[i];
        std::string detail;
        if (A.showReservations) {
            detail = shared() && !b.ownerName.empty() ? "Reserved by " + firstName(b.ownerName) : "Reserved";
            if (b.expectedDate > 0) detail += " · expected around " + formatDate(b.expectedDate);
            y += bookRow(cr, b, y, detail, "", nullptr);
        } else {
            int d = daysLeft(b.expires);
            detail = "Due " + formatDate(b.expires) +
                     (d >= 0 ? " · " + std::to_string(d) + (d == 1 ? " day left" : " days left") : "");
            if (shared() && !b.ownerName.empty()) detail = firstName(b.ownerName) + " · " + detail;
            if (b.blue) detail += "\nAlways available";
            // Real returns aren't built yet; only the demo accounts return here.
            if (A.core->mocked()) y += bookRow(cr, b, y, detail, "Return", [b]() { doReturn(b); });
            else y += bookRow(cr, b, y, detail, "", nullptr);
        }
    }
    pager(cr, pages);
}

static void runSearch(const std::string& q) {
    A.query = q;
    A.results.clear();
    A.page = 0;
    A.loading = true;
    A.status.clear();
    redraw();
    async<std::pair<std::vector<Book>, std::pair<int, std::string>>>(
        [q]() {
            std::string err;
            int total = 0;
            auto r = A.core->search(q, 0, total, err);
            return std::make_pair(r, std::make_pair(total, err));
        },
        [](auto r) {
            A.loading = false;
            A.results = r.first;
            A.resultsTotal = r.second.first;
            A.status = r.second.second;
            if (A.status.empty() && A.results.empty()) A.status = "Nothing found for “" + A.query + "”.";
            redraw();
        });
}

static void drawSearch(cairo_t* cr) {
    header(cr, "Search", false);
    // Kindle-style search field: rounded box, magnifier, real GtkEntry on top.
    double bx = px(MARGIN), by = contentTop() + px(30), bw = A.W - 2 * px(MARGIN), bh = px(100);
    roundRect(cr, bx, by, bw, bh, px(14));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    icon(cr, Icon::Search, bx + px(28), by + px(25), px(50));
    gtk_fixed_move(GTK_FIXED(A.fixed), A.searchEntry, (int)(bx + px(100)), (int)(by + px(18)));
    gtk_widget_set_size_request(A.searchEntry, (int)(bw - px(130)), (int)(bh - px(36)));
    double y = by + bh + px(30);
    if (!A.query.empty() && !A.loading && A.status.empty()) {
        std::string n = std::to_string(A.resultsTotal) + (A.resultsTotal == 1 ? " result" : " results") +
                        " for “" + A.query + "”";
        text(cr, px(MARGIN), y, n, 28, false, 0.35);
    }
    y += px(50);
    rule(cr, 0, y, A.W, 0.85);
    if (A.loading) { centerMessage(cr, "Searching…"); return; }
    if (A.results.empty()) {
        centerMessage(cr, A.status.empty() ? "Search the library by title, author or subject." : A.status);
        return;
    }
    bookList(cr, A.results, y, searchDetail);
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
                       [](std::string err) { afterAccountChange(err, "Borrowed. It's on My Loans."); });
}

static void reserveAs(const std::string& accountId) {
    A.busy = true;
    std::string id = A.title.id;
    redraw();
    async<std::string>([id, accountId]() { std::string e; A.core->reserve(id, accountId, e); return e; },
                       [](std::string err) { afterAccountChange(err, "Reserved. You'll get it when it's your turn."); });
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
            out.push_back({p, std::to_string(a.ebookLoansUsed) + " of " + std::to_string(a.ebookLoansMax) + " loans used"});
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
                           if (A.screen == Screen::Title) afterAccountChange("", "Returned.");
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

static void drawTitle(cairo_t* cr) {
    header(cr, "", true);
    const Book& b = A.title;
    double x = px(MARGIN), y = contentTop() + px(40);
    double cw = px(320), ch = px(480);
    cover(cr, b, x, y, cw, ch);
    double tx = x + cw + px(50), tw = A.W - tx - px(MARGIN);
    double ty = y;
    ty += text(cr, tx, ty, b.title, 48, true, 0, tw, 4) + px(14);
    if (!b.author.empty()) ty += text(cr, tx, ty, b.author, 34, false, 0.1, tw, 2) + px(24);
    std::vector<std::string> facts;
    std::string f = formatList(b);
    if (!f.empty()) facts.push_back(f);
    if (!b.year.empty()) facts.push_back(b.year);
    if (!b.publisher.empty()) facts.push_back(b.publisher);
    if (!b.series.empty()) facts.push_back("Series: " + b.series);
    for (auto& fact : facts) ty += text(cr, tx, ty, fact, 30, false, 0.35, tw, 2) + px(6);
    if (b.blue) chip(cr, tx, ty + px(14), "Always available");

    double by = y + ch + px(50), bw = A.W - 2 * px(MARGIN), bh = px(104);
    if (!A.titleLoaded) {
        text(cr, x, by, "Loading…", 30, false, 0.35);
    } else {
        bool onLoan = !b.loanId.empty();
        bool reserved = !b.reservationId.empty();
        bool hasEbook = std::find(b.formats.begin(), b.formats.end(), "ebook") != b.formats.end();
        std::string state, sub;
        if (onLoan) {
            int d = daysLeft(b.expires);
            state = (shared() && !b.ownerName.empty() ? "On loan to " + firstName(b.ownerName) : std::string("On loan")) +
                    " until " + formatDate(b.expires);
            sub = d >= 0 ? std::to_string(d) + (d == 1 ? " day left." : " days left.") + " Read it in the Biblo app for now."
                         : "Read it in the Biblo app for now.";
        } else if (reserved) {
            state = shared() && !b.ownerName.empty() ? "Reserved by " + firstName(b.ownerName) : "Reserved";
            sub = b.expectedDate > 0 ? "Expected around " + formatDate(b.expectedDate) + "." : "You'll get it when it's your turn.";
        } else if (!hasEbook) {
            state = "Not available as an ebook";
            sub = "Biblo has this as " + f + " only.";
        } else if (b.availability == "available") {
            state = "Available to borrow";
            sub = b.blue ? "Always available: doesn't count toward your loans." : "Uses one of your ebook loans.";
            if (!A.core->mocked()) sub = "Borrowing from the Kindle isn't available yet. Borrow it in the Biblo app.";
        } else if (b.availability == "reservable") {
            state = "All copies are out";
            sub = "Reserve it and borrow it when it's your turn.";
        } else {
            state = "Can't be borrowed right now";
        }
        text(cr, x, by, state, 32, true);
        if (!sub.empty()) { text(cr, x, by + px(46), sub, 28, false, 0.35, bw, 1); by += px(46); }
        by += px(70);
        double half = (bw - px(24)) / 2;
        if (onLoan) {
            button(cr, x, by, half, bh, "Read", true, nullptr, false);
            Book copy = b;
            button(cr, x + half + px(24), by, half, bh, A.busy ? "Returning…" : "Return", false,
                   [copy]() { doReturn(copy); }, !A.busy && A.core->mocked());
        } else if (reserved) {
            button(cr, x, by, half, bh, "Reserved", true, nullptr, false);
            button(cr, x + half + px(24), by, half, bh, b.favorite ? "On your list" : "Want to read", false, doFavorite);
        } else {
            // Real borrowing isn't built yet; the demo accounts can borrow.
            bool canBorrow = hasEbook && b.availability == "available" && A.core->mocked();
            bool canReserve = hasEbook && b.availability == "reservable";
            if (canReserve)
                button(cr, x, by, half, bh, A.busy ? "Reserving…" : "Reserve", true, doReserve, !A.busy);
            else
                button(cr, x, by, half, bh, A.busy ? "Borrowing…" : "Borrow", true, doBorrow, canBorrow && !A.busy);
            button(cr, x + half + px(24), by, half, bh, b.favorite ? "On your list" : "Want to read", false, doFavorite);
        }
        by += bh + px(40);
    }

    // Related lists: author, series, recommendations.
    double bottom = contentBottom() + px(PAGER);
    std::vector<const Related*> rel;
    for (const auto& r : b.related)
        if (r.type == "AUTHOR" || r.type == "SERIES" || r.type == "RECOMMENDATION") rel.push_back(&r);
    if (rel.size() > 2) rel.resize(2);
    double relH = rel.empty() ? 0 : px(40) + rel.size() * px(96);
    if (!b.description.empty()) {
        text(cr, x, by, "About this book", 34, true);
        by += px(60);
        int lines = std::max(1, (int)((bottom - relH - by - px(20)) / px(42)));
        by += text(cr, x, by, b.description, 30, false, 0.1, bw, lines) + px(30);
    }
    if (!rel.empty() && by + relH <= bottom + px(10)) {
        by = bottom - relH;
        rule(cr, x, by, bw, 0.85);
        by += px(20);
        for (size_t i = 0; i < rel.size(); ++i) {
            const Related& r = *rel[i];
            std::string label = r.type == "AUTHOR" ? "More by " + r.title
                              : r.type == "SERIES" ? "Series: " + r.title
                              : "Readers also borrowed";
            text(cr, x, by + px(24), label, 32, false, 0, bw - px(80), 1);
            icon(cr, Icon::Next, x + bw - px(48), by + px(22), px(44));
            Related copy = r;
            if (copy.type == "RECOMMENDATION") copy.title = "Readers also borrowed";
            hit(x, by, bw, px(96), [copy]() { openRelated(copy); });
            by += px(96);
            rule(cr, x, by - px(2), bw, 0.9);
        }
    }
    if (!A.status.empty()) {
        double sy = contentBottom() + px(20);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, 0, sy - px(10), A.W, px(70));
        cairo_fill(cr);
        text(cr, x, sy, A.status, 28, true, 0, bw, 1);
    }
}

// Kindle Settings-style rows: label left, value right, hairline between.
static double settingRow(cairo_t* cr, double y, const std::string& label, const std::string& value,
                         const std::string& sub = "", std::function<void()> onTap = nullptr, bool compact = false) {
    double h = !sub.empty() ? px(150) : compact ? px(100) : px(120);
    double ty = compact ? px(26) : px(34);
    text(cr, px(MARGIN), y + ty, label, 34, true);
    if (!sub.empty()) text(cr, px(MARGIN), y + px(84), sub, 28, false, 0.35, A.W - 2 * px(MARGIN) - px(300), 1);
    double vw = textWidth(cr, value, 32, false);
    text(cr, A.W - px(MARGIN) - vw, y + ty + px(2), value, 32, false, 0.2);
    if (onTap) hit(0, y, A.W, h, onTap);
    rule(cr, px(MARGIN), y + h, A.W - 2 * px(MARGIN), 0.85);
    return h;
}

static void drawAccount(cairo_t* cr) {
    header(cr, "Account", false);
    if (!A.accountLoaded) { centerMessage(cr, A.loading ? "Loading…" : A.status); return; }
    const AccountInfo& a = A.account;
    bool many = shared();
    double y = contentTop() + px(20);
    auto section = [&](const std::string& t) {
        gchar* up = g_utf8_strup(t.c_str(), -1);
        text(cr, px(MARGIN), y + px(many ? 14 : 20), up, 26, true, 0.4);
        g_free(up);
        y += px(many ? 56 : 70);
    };
    auto addPerson = []() { A.addingPerson = true; A.back = {Screen::Account}; go(Screen::Login); };
    if (many) {
        // Everyone on this device; tap a name to switch, no PIN.
        section("PEOPLE ON THIS KINDLE");
        for (const auto& p : A.people) {
            Person copy = p;
            y += settingRow(cr, y, p.name, p.active ? "Active" : "Switch  ›", "", p.active ? std::function<void()>() : [copy]() {
                std::string e;
                A.core->switchTo(copy.id, e);
                loadPeople();
                A.accountLoaded = false;
                go(Screen::Account);
            }, true);
        }
        y += settingRow(cr, y, "Add another person", "+", "", addPerson, true);
        y += px(16);
        section(a.name + "'s card");
    } else {
        section("LIBRARY CARD");
        if (!a.name.empty()) y += settingRow(cr, y, "Name", a.name);
    }
    y += settingRow(cr, y, "Card", a.cardMasked, "", nullptr, many);
    y += settingRow(cr, y, "Library", a.libraryName, "", nullptr, many);
    y += px(many ? 16 : 30);
    section("BORROWING");
    y += settingRow(cr, y, "Ebook loans", std::to_string(a.ebookLoansUsed) + " of " + std::to_string(a.ebookLoansMax),
                    many ? "" : "Loans run " + std::to_string(a.loanDays) + " days. Always-available titles are extra.",
                    nullptr, many);
    y += settingRow(cr, y, "Audiobook loans", std::to_string(a.audioLoansUsed) + " of " + std::to_string(a.audioLoansMax), "", nullptr, many);
    y += settingRow(cr, y, "Reservations", std::to_string(a.reservations) + " of " + std::to_string(a.maxReservations), "", nullptr, many);
    y += settingRow(cr, y, "Want to read", std::to_string(a.wantToRead), "", nullptr, many);
    if (!many) y += settingRow(cr, y, "Add another person", "+", "", addPerson);
    y += px(many ? 24 : 36);
    std::string id = a.id;
    button(cr, px(MARGIN), y, A.W - 2 * px(MARGIN), px(104), many ? "Sign out " + firstName(a.name) : "Sign out", false, [id]() {
        A.core->logout(id);
        loadPeople();
        A.loans.clear(); A.loansLoaded = false; A.accountLoaded = false;
        go(A.core->loggedIn() ? Screen::Account : Screen::Login);
    });
    // The demo note goes below the button, and only where it fits.
    if (A.core->mocked() && y + px(104) + px(60) <= A.H - px(NAV))
        text(cr, px(MARGIN), y + px(104) + px(16), "Demo accounts: sign-in and borrowing are simulated in this build.",
             26, false, 0.4, A.W - 2 * px(MARGIN), 2);
}

// "Borrow on whose card?": a panel over the title page.
static void drawChooser(cairo_t* cr) {
    A.hits.clear();  // only the panel is tappable while it is open
    double w = A.W - 2 * px(MARGIN), x = px(MARGIN);
    double rowH = px(120);
    double h = px(130) + (A.chooser.options.size() + 1) * rowH + px(20);
    double y = (A.H - h) / 2;
    cairo_set_source_rgb(cr, 1, 1, 1);
    roundRect(cr, x, y, w, h, px(18));
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(4));
    cairo_stroke(cr);
    std::string q = std::string(A.chooser.reserve ? "Reserve" : "Borrow") + " “" + A.title.title + "” on whose card?";
    text(cr, x + px(40), y + px(36), q, 36, true, 0, w - px(80), 2);
    y += px(130);
    for (const auto& c : A.chooser.options) {
        rule(cr, x, y, w, 0.8);
        text(cr, x + px(40), y + px(22), c.person.name, 36, true, 0, w - px(80), 1);
        text(cr, x + px(40), y + px(70), c.detail, 28, false, 0.35, w - px(80), 1);
        std::string id = c.person.id;
        bool reserve = A.chooser.reserve;
        hit(x, y, w, rowH, [id, reserve]() { A.chooser.open = false; reserve ? reserveAs(id) : borrowAs(id); });
        y += rowH;
    }
    rule(cr, x, y, w, 0.8);
    double cw = textWidth(cr, "Cancel", 34, true);
    text(cr, x + (w - cw) / 2, y + px(38), "Cancel", 34, true);
    hit(x, y, w, rowH, []() { A.chooser.open = false; redraw(); });
}

static void doLogin();

static void drawLogin(cairo_t* cr) {
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    double y = px(200);
    y += text(cr, x, y, A.addingPerson ? "Add a person" : "Biblo", 72, true) + px(16);
    y += text(cr, x, y, A.addingPerson
                  ? "Sign in with another library card. Everyone stays signed in, and you switch between people on the Account page."
                  : "Sign in with your library card to borrow ebooks from Danish public libraries.",
              32, false, 0.25, w, 3) + px(70);
    const char* labels[] = {"Library", "Card number or CPR", "PIN"};
    for (int i = 0; i < 3; ++i) {
        text(cr, x, y, labels[i], 30, true);
        y += px(54);
        roundRect(cr, x, y, w, px(100), px(14));
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_set_line_width(cr, px(3));
        cairo_stroke(cr);
        if (i == 0) {
            text(cr, x + px(30), y + px(28), A.libraryName.empty() ? "Choose your library" : A.libraryName, 34, false,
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
    button(cr, x, y, w, px(110), A.loading ? "Signing in…" : "Sign in", true, doLogin, !A.loading);
    y += px(150);
    if (!A.status.empty()) text(cr, x, y, A.status, 30, true, 0, w, 3);
    std::string note = A.core->mocked()
        ? "Demo build: sign-in is simulated, nothing is sent to the library."
        : "Your card number and PIN go only to your library's login. The PIN is never stored.";
    text(cr, x, A.H - px(140), note, 26, false, 0.4, w, 2);
    if (!A.back.empty()) {
        icon(cr, Icon::Back, px(30), px(50), px(56), true);
        hit(0, 0, px(130), px(150), goBack);
    }
}

static void drawLibraries(cairo_t* cr) {
    header(cr, "Choose your library", true);
    if (A.libraries.empty()) { centerMessage(cr, A.loading ? "Loading…" : A.status); return; }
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
            if (A.core->setLibrary(copy.id, err)) { A.libraryName = copy.name; A.shelves.clear(); goBack(); }
            else { A.status = err; redraw(); }
        });
        y += rowH;
        rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
    }
    pager(cr, pages);
}

// ---------------------------------------------------------------- navigation

static void hideEntries() {
    gtk_widget_hide(A.searchEntry);
    gtk_widget_hide(A.cardEntry);
    gtk_widget_hide(A.pinEntry);
}

static void loadLoans() {
    A.loading = true;
    async<std::pair<std::pair<std::vector<Book>, std::vector<Book>>, std::string>>(
        []() {
            std::string e;
            auto l = A.core->loans(e);
            auto r = A.core->reservations(e);
            return std::make_pair(std::make_pair(l, r), e);
        },
        [](auto r) {
            A.loading = false;
            A.loans = r.first.first;
            A.reservations = r.first.second;
            A.status = r.second;
            A.loansLoaded = r.second.empty();
            redraw();
        });
}

static void go(Screen s) {
    // Browsing works signed out (the API allows it); loans and account need a card.
    if ((s == Screen::Loans || s == Screen::Account) && !A.core->loggedIn()) s = Screen::Login;
    A.screen = s;
    A.page = 0;
    A.status.clear();
    A.chooser.open = false;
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
        break;
    case Screen::Home:
        if (A.shelves.empty()) {
            A.loading = true;
            async<std::pair<std::vector<Shelf>, std::string>>(
                []() { std::string e; auto s2 = A.core->frontPage(e); return std::make_pair(s2, e); },
                [](auto r) { A.loading = false; A.shelves = r.first; A.status = r.second; redraw(); });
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
    if (A.core->agencyId().empty()) { A.status = "Choose your library first."; redraw(); return; }
    if (card.empty() || pin.empty()) { A.status = "Enter your card number and PIN."; redraw(); return; }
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
    case Screen::Search: drawSearch(cr); break;
    case Screen::Loans: drawLoans(cr); break;
    case Screen::Title: drawTitle(cr); break;
    case Screen::Account: drawAccount(cr); break;
    }
    if (A.screen != Screen::Login && A.screen != Screen::Libraries) bottomNav(cr);
    if (A.chooser.open && A.screen == Screen::Title) drawChooser(cr);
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
    A.cardEntry = makeEntry(false);
    A.pinEntry = makeEntry(true);
    g_signal_connect(A.pinEntry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer) { doLogin(); }), nullptr);

    gtk_widget_show_all(A.window);
    loadPeople();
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
