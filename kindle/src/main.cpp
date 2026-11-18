// eReolen for Kindle: the native GTK2 app.
//
// The whole screen is drawn with cairo/pango into one drawing area, the way the
// Kindle's own pages look: white, black type, hairline rules, paged (never
// scrolled) lists and a bottom tab bar. Real GtkEntry widgets are laid over the
// drawing only where text is typed, so on the device the system keyboard opens.
//
// Same binary on the desktop: run it at Kindle resolution under Xvfb to preview.
//   --size WxH         window size (default 1236x1648, Paperwhite 5)
//   --shot DIR         run --steps, save DIR/<step>.png after each, then exit
//   --steps a,b,c      home | loans | search=<q> | title=<id|loan1> | account | login
#include "core.h"

#include <gtk/gtk.h>
#include <pango/pangocairo.h>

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

enum class Screen { Login, Home, Search, Loans, Title, Account };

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
    std::vector<Screen> back;   // title page returns to where it came from
    int page = 0;
    std::string status;         // one-line message under the header
    bool loading = false;

    std::vector<Shelf> shelves;
    std::vector<Book> loans;
    bool loansLoaded = false;
    std::vector<Book> results;
    int resultsTotal = 0;
    std::string query;
    Book title;
    bool titleLoaded = false;
    AccountInfo account;
    bool accountLoaded = false;
    std::map<std::string, std::string> work;   // id -> "Downloading…" etc.
    bool borrowArmed = false;
    bool borrowing = false;

    std::map<std::string, GdkPixbuf*> covers;  // id -> grayscale pixbuf (original size)
    std::map<std::string, bool> coverRequested;

    struct Hit { double x, y, w, h; std::function<void()> fn; };
    std::vector<Hit> hits;
};

static App A;
static const char* FONT = "Amazon Ember,Inter,Noto Sans,DejaVu Sans";

static void redraw() { gtk_widget_queue_draw(A.area); }
static void go(Screen s, bool push = false);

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

// Kindle-style button: filled black (primary) or 2px black outline, rounded.
static void button(cairo_t* cr, double x, double y, double w, double h, const std::string& label,
                   bool primary, std::function<void()> fn, bool enabled = true) {
    roundRect(cr, x, y, w, h, px(12));
    if (primary && enabled) {
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_fill(cr);
    } else {
        cairo_set_source_rgb(cr, enabled ? 0 : 0.6, enabled ? 0 : 0.6, enabled ? 0 : 0.6);
        cairo_set_line_width(cr, px(3));
        cairo_stroke(cr);
    }
    double tw = textWidth(cr, label, 34, true);
    PangoLayout* l = layout(cr, label, 34, true);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    double g = primary && enabled ? 1.0 : (enabled ? 0.0 : 0.6);
    cairo_set_source_rgb(cr, g, g, g);
    cairo_move_to(cr, x + (w - tw) / 2, y + (h - lh) / 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    if (enabled && fn) hit(x, y, w, h, fn);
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

static void header(cairo_t* cr, const std::string& title, bool canGoBack) {
    double x = px(MARGIN);
    if (canGoBack) {
        icon(cr, Icon::Back, px(30), px(HEADER / 2 - 28), px(56), true);
        hit(0, 0, px(130), px(HEADER), []() {
            Screen prev = A.back.empty() ? Screen::Home : A.back.back();
            if (!A.back.empty()) A.back.pop_back();
            go(prev);
        });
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

static void bottomNav(cairo_t* cr) {
    double y = A.H - px(NAV);
    rule(cr, 0, y, A.W, 0.8);
    struct Tab { Icon ic; const char* label; Screen sc; };
    Tab tabs[] = {{Icon::Home, "Home", Screen::Home}, {Icon::Search, "Search", Screen::Search},
                  {Icon::Book, "My Loans", Screen::Loans}, {Icon::Person, "Account", Screen::Account}};
    double tw = A.W / 4.0;
    for (int i = 0; i < 4; ++i) {
        bool sel = A.screen == tabs[i].sc || (A.screen == Screen::Title && !A.back.empty() && A.back.back() == tabs[i].sc);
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

// A list row in the Kindle library's list view: cover, title, author, one detail line.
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
        if (action == "On Kindle") {
            icon(cr, Icon::Check, bx + px(10), by + px(18), px(46), true);
            text(cr, bx + px(70), by + px(22), action, 30, true);
        } else if (onAction) {
            button(cr, bx, by, btnW, px(84), action, false, onAction);
        } else {
            text(cr, bx, by + px(22), action, 30, false, 0.35, btnW, 1);
        }
    }
    rule(cr, px(MARGIN), y + rowH, A.W - 2 * px(MARGIN), 0.85);
    return rowH;
}

static int rowsPerPage(double top) { return std::max(1, (int)((contentBottom() - top) / px(272))); }

static std::string onKindlePath(const Book& b);
static void startDownload(const Book& b);

static void drawHome(cairo_t* cr) {
    header(cr, "eReolen", false);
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

static void drawLoans(cairo_t* cr) {
    header(cr, "My Loans", false);
    if (!A.loansLoaded) { centerMessage(cr, A.loading ? "Loading…" : A.status); return; }
    // Library-style filter tabs.
    double y = contentTop() + px(24);
    int onKindle = 0;
    for (auto& b : A.loans) if (!onKindlePath(b).empty()) ++onKindle;
    std::string t1 = "All (" + std::to_string(A.loans.size()) + ")";
    std::string t2 = "On this Kindle (" + std::to_string(onKindle) + ")";
    text(cr, px(MARGIN), y, t1, 32, true);
    double w1 = textWidth(cr, t1, 32, true);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_rectangle(cr, px(MARGIN), y + px(52), w1, px(5));
    cairo_fill(cr);
    text(cr, px(MARGIN) + w1 + px(60), y, t2, 32, false, 0.35);
    y += px(80);
    rule(cr, 0, y, A.W, 0.85);
    if (A.loans.empty()) { centerMessage(cr, "No loans right now.\nBorrow a book from Home or Search."); return; }
    int per = rowsPerPage(y);
    int pages = ((int)A.loans.size() + per - 1) / per;
    A.page = std::min(A.page, pages - 1);
    for (int i = A.page * per; i < (int)A.loans.size() && i < (A.page + 1) * per; ++i) {
        const Book& b = A.loans[i];
        int d = daysLeft(b.expires);
        std::string detail = "Expires " + formatDate(b.expires) +
            (d >= 0 ? " · " + std::to_string(d) + (d == 1 ? " day left" : " days left") : "");
        std::string action;
        std::function<void()> fn;
        if (b.recordType == "audiobook") action = "Audiobook";
        else if (A.work.count(b.id)) action = A.work[b.id];
        else if (!onKindlePath(b).empty()) action = "On Kindle";
        else { action = "Download"; fn = [b]() { startDownload(b); }; }
        y += bookRow(cr, b, y, detail, action, fn);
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
            if (A.status.empty() && A.results.empty()) A.status = "No ebooks found for “" + A.query + "”.";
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
        std::string n = std::to_string(A.resultsTotal) + " results for “" + A.query + "” · ebooks";
        text(cr, px(MARGIN), y, n, 28, false, 0.35);
    }
    y += px(50);
    rule(cr, 0, y, A.W, 0.85);
    if (A.loading) { centerMessage(cr, "Searching…"); return; }
    if (A.results.empty()) {
        centerMessage(cr, A.status.empty() ? "Search eReolen by title, author or subject." : A.status);
        return;
    }
    int per = rowsPerPage(y);
    int pages = ((int)A.results.size() + per - 1) / per;
    A.page = std::min(A.page, pages - 1);
    for (int i = A.page * per; i < (int)A.results.size() && i < (A.page + 1) * per; ++i) {
        const Book& b = A.results[i];
        std::string detail = b.year;
        if (!b.publisher.empty()) detail += (detail.empty() ? "" : " · ") + b.publisher;
        y += bookRow(cr, b, y, detail, "", nullptr);
    }
    pager(cr, pages);
}

static void onBorrowTap() {
    if (!A.core->loggedIn()) { go(Screen::Login); return; }
    if (!A.borrowArmed) { A.borrowArmed = true; redraw(); return; }
    A.borrowArmed = false;
    A.borrowing = true;
    std::string id = A.title.id;
    redraw();
    async<std::string>([id]() { std::string e; A.core->borrow(id, e); return e; }, [](std::string err) {
        A.borrowing = false;
        if (!err.empty()) { A.status = err; redraw(); return; }
        A.loansLoaded = false;
        go(Screen::Title);  // reload: now on loan, with Download
        A.status = "Borrowed.";
    });
}

static void drawTitle(cairo_t* cr) {
    header(cr, "", true);
    const Book& b = A.title;
    double x = px(MARGIN), y = contentTop() + px(40);
    double cw = px(400), ch = px(600);
    cover(cr, b, x, y, cw, ch);
    double tx = x + cw + px(50), tw = A.W - tx - px(MARGIN);
    double ty = y;
    ty += text(cr, tx, ty, b.title, 48, true, 0, tw, 4) + px(14);
    if (!b.author.empty()) ty += text(cr, tx, ty, b.author, 34, false, 0.1, tw, 2) + px(24);
    std::vector<std::string> facts;
    if (!b.recordType.empty()) facts.push_back(b.recordType == "ebook" ? "Ebook" : b.recordType);
    if (!b.year.empty()) facts.push_back(b.year);
    if (!b.publisher.empty()) facts.push_back(b.publisher);
    for (auto& f : facts) ty += text(cr, tx, ty, f, 30, false, 0.35, tw, 1) + px(6);

    double by = y + ch + px(50), bw = A.W - 2 * px(MARGIN), bh = px(104);
    bool onLoan = b.expires > 0;
    if (!A.titleLoaded) {
        text(cr, x, by, "Loading…", 30, false, 0.35);
    } else {
        bool loanable = b.loanStatus == "loanable";
        std::string state = onLoan ? "On loan · expires " + formatDate(b.expires)
                          : loanable ? "Available to borrow"
                          : b.loanStatus == "reservable" ? "All copies are out · you can reserve it"
                          : b.loanStatus.empty() ? "Sign in to borrow"
                          : "Can't be borrowed with your card right now";
        text(cr, x, by, state, 32, true);
        if (!onLoan && loanable) {
            std::string cost = b.blue ? "Always available: doesn't count toward your loans"
                                      : "Uses 1 of your loans for 30 days. Loans can't be returned early.";
            text(cr, x, by + px(46), cost, 28, false, 0.35, bw, 1);
            by += px(46);
        }
        by += px(70);
        if (onLoan) {
            if (A.work.count(b.id)) button(cr, x, by, bw, bh, A.work[b.id], true, nullptr, false);
            else if (!onKindlePath(b).empty()) button(cr, x, by, bw, bh, "On this Kindle · Read now", true, []() {});
            else button(cr, x, by, bw, bh, "Download to Kindle", true, [b]() { startDownload(b); });
        } else {
            // A loan can't be returned, so borrowing takes two taps and says what it costs.
            button(cr, x, by, bw, bh, A.borrowing ? "Borrowing…" : A.borrowArmed ? "Tap again to borrow" : "Borrow",
                   true, onBorrowTap, loanable && !A.borrowing);
        }
        by += bh + px(24);
        button(cr, x, by, bw, bh, "Want to read", false, []() {});
        by += bh + px(50);
    }
    if (!b.description.empty()) {
        text(cr, x, by, "Description", 34, true);
        by += px(60);
        int lines = std::max(1, (int)((contentBottom() + px(PAGER) - by) / px(46)));
        text(cr, x, by, b.description, 30, false, 0.1, bw, lines);
    }
    if (!A.status.empty()) text(cr, x, contentBottom() + px(20), A.status, 28, false, 0.35, bw, 1);
}

// Kindle Settings-style rows: label left, value right, hairline between.
static double settingRow(cairo_t* cr, double y, const std::string& label, const std::string& value,
                         const std::string& sub = "") {
    double h = sub.empty() ? px(120) : px(150);
    text(cr, px(MARGIN), y + px(34), label, 34, true);
    if (!sub.empty()) text(cr, px(MARGIN), y + px(84), sub, 28, false, 0.35, A.W - 2 * px(MARGIN), 1);
    double vw = textWidth(cr, value, 32, false);
    text(cr, A.W - px(MARGIN) - vw, y + px(36), value, 32, false, 0.2);
    rule(cr, px(MARGIN), y + h, A.W - 2 * px(MARGIN), 0.85);
    return h;
}

static void drawAccount(cairo_t* cr) {
    header(cr, "Account", false);
    if (!A.accountLoaded) { centerMessage(cr, A.loading ? "Loading…" : A.status); return; }
    const AccountInfo& a = A.account;
    double y = contentTop() + px(20);
    text(cr, px(MARGIN), y + px(20), "LIBRARY CARD", 26, true, 0.4);
    y += px(70);
    y += settingRow(cr, y, "Card", a.cardMasked);
    y += settingRow(cr, y, "Library", a.libraryName);
    y += px(40);
    text(cr, px(MARGIN), y + px(20), "BORROWING", 26, true, 0.4);
    y += px(70);
    y += settingRow(cr, y, "Ebook loans", std::to_string(a.loans) + " of " + std::to_string(a.maxLoans),
                    "Loans run for 30 days and cannot be returned early");
    y += settingRow(cr, y, "Reservations", std::to_string(a.reservations) + " of " + std::to_string(a.maxReservations));
    y += settingRow(cr, y, "Want to read", std::to_string(a.wantToRead));
    y += px(40);
    text(cr, px(MARGIN), y + px(20), "THIS KINDLE", 26, true, 0.4);
    y += px(70);
    y += settingRow(cr, y, "Books open in", "Kindle reader", "Converted on the Kindle to AZW3");
    y += px(50);
    button(cr, px(MARGIN), y, A.W - 2 * px(MARGIN), px(104), "Sign out", false, []() {
        A.core->logout();
        A.loans.clear(); A.loansLoaded = false; A.accountLoaded = false;
        go(Screen::Login);
    });
}

static void doLogin();

static void drawLogin(cairo_t* cr) {
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    double y = px(220);
    y += text(cr, x, y, "eReolen", 72, true) + px(16);
    y += text(cr, x, y, "Sign in with your library card to borrow and read ebooks from Danish public libraries.",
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
            const char* code = getenv("EREOL_LIBRARY");
            auto lib = libraryDisplayName(code ? code : "odensebib");
            text(cr, x + px(30), y + px(28), lib, 34);
            icon(cr, Icon::Next, x + w - px(70), y + px(25), px(50));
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
    text(cr, x, A.H - px(140), "Your card number and PIN are sent only to eReolen. The PIN is never stored.",
         26, false, 0.4, w, 2);
}

// ---------------------------------------------------------------- download pipeline

static std::string docsDir() {
    const char* d = getenv("EREOLEN_DOCUMENTS");
    return d ? d : A.core->dataDir() + "/documents";
}

static std::string safeName(const Book& b) {
    std::string n = b.id;
    for (auto& c : n) if (c == ':' || c == '/') c = '_';
    return n;
}

static std::string onKindlePath(const Book& b) {
    std::string p = docsDir() + "/" + safeName(b) + ".azw3";
    return fs::exists(p) ? p : "";
}

// ticket (.acsm) → ereolen-adept fulfil → decrypted EPUB → ereolen-convert → AZW3,
// renamed into documents/ in one step so the scanner never sees a half file.
static void startDownload(const Book& b) {
    A.work[b.id] = "Downloading…";
    redraw();
    async<std::string>([b]() -> std::string {
        std::string err;
        std::string acsm = A.core->downloadTicket(b.id, err);
        if (acsm.empty()) return "error:" + err;
        const char* adept = getenv("EREOLEN_ADEPT");
        const char* conv = getenv("EREOLEN_CONVERT");
        if (!adept || !conv) return "error:ereolen-adept is not installed";
        std::string tmp = A.core->dataDir() + "/tmp";
        fs::create_directories(tmp);
        fs::create_directories(docsDir());
        std::string epub = tmp + "/" + safeName(b) + ".epub";
        std::string cmd = std::string(adept) + " fulfil '" + acsm + "' '" + epub + "' >/dev/null 2>" + tmp + "/adept.log";
        if (std::system(cmd.c_str()) != 0) return "error:Fulfilment failed (see adept.log)";
        std::string outDir = tmp + "/conv";
        fs::remove_all(outDir);
        fs::create_directories(outDir);
        cmd = std::string(conv) + " --no-push --out-dir '" + outDir + "' '" + epub + "' >/dev/null 2>" + tmp + "/convert.log";
        if (std::system(cmd.c_str()) != 0) return "error:Conversion failed (see convert.log)";
        for (auto& f : fs::directory_iterator(outDir)) {
            if (f.path().extension() == ".azw3") {
                fs::rename(f.path(), docsDir() + "/" + safeName(b) + ".azw3");
                fs::remove(epub);  // the decrypted EPUB never stays around
                return "ok";
            }
        }
        return "error:Converter produced no AZW3";
    }, [id = b.id](std::string r) {
        A.work.erase(id);
        if (r.rfind("error:", 0) == 0) A.status = r.substr(6);
        redraw();
    });
}

// ---------------------------------------------------------------- navigation

static void hideEntries() {
    gtk_widget_hide(A.searchEntry);
    gtk_widget_hide(A.cardEntry);
    gtk_widget_hide(A.pinEntry);
}

static void loadLoans() {
    A.loading = true;
    async<std::pair<std::vector<Book>, std::string>>(
        []() { std::string e; auto l = A.core->loans(e); return std::make_pair(l, e); },
        [](auto r) { A.loading = false; A.loans = r.first; A.status = r.second; A.loansLoaded = r.second.empty(); redraw(); });
}

static void go(Screen s, bool) {
    // Browsing works signed out (the API allows it); loans and account need a card.
    if ((s == Screen::Loans || s == Screen::Account) && !A.core->loggedIn()) s = Screen::Login;
    A.screen = s;
    A.page = 0;
    A.status.clear();
    A.borrowArmed = false;
    hideEntries();
    switch (s) {
    case Screen::Login:
        gtk_widget_show(A.cardEntry);
        gtk_widget_show(A.pinEntry);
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
    case Screen::Loans:
        loadLoans();
        break;
    case Screen::Title: {
        std::string id = A.title.id;
        async<std::pair<std::optional<Book>, std::string>>(
            [id]() { std::string e; auto b = A.core->product(id, e); return std::make_pair(b, e); },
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
        A.loading = true;
        async<std::pair<AccountInfo, std::string>>(
            []() { std::string e; auto a = A.core->account(e); return std::make_pair(a, e); },
            [](auto r) { A.loading = false; A.account = r.first; A.accountLoaded = true; A.status = r.second; redraw(); });
        break;
    }
    redraw();
}

static void doLogin() {
    std::string card = gtk_entry_get_text(GTK_ENTRY(A.cardEntry));
    std::string pin = gtk_entry_get_text(GTK_ENTRY(A.pinEntry));
    if (card.empty() || pin.empty()) { A.status = "Enter your card number and PIN."; redraw(); return; }
    const char* code = getenv("EREOL_LIBRARY");
    std::string lib = code ? code : "odensebib";
    A.loading = true;
    A.status.clear();
    redraw();
    async<std::string>([card, pin, lib]() { std::string e; A.core->login(card, pin, lib, e); return e; },
                       [](std::string err) {
                           A.loading = false;
                           gtk_entry_set_text(GTK_ENTRY(A.pinEntry), "");
                           if (!err.empty()) { A.status = err; redraw(); return; }
                           go(Screen::Loans);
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
    case Screen::Home: drawHome(cr); break;
    case Screen::Search: drawSearch(cr); break;
    case Screen::Loans: drawLoans(cr); break;
    case Screen::Title: drawTitle(cr); break;
    case Screen::Account: drawAccount(cr); break;
    }
    if (A.screen != Screen::Login) bottomNav(cr);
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

static void runStep(const std::string& st) {
    auto eq = st.find('=');
    std::string k = st.substr(0, eq), v = eq == std::string::npos ? "" : st.substr(eq + 1);
    if (k == "home") go(Screen::Home);
    else if (k == "loans") go(Screen::Loans);
    else if (k == "account") go(Screen::Account);
    else if (k == "login") { A.screen = Screen::Login; hideEntries(); gtk_widget_show(A.cardEntry); gtk_widget_show(A.pinEntry); redraw(); }
    else if (k == "search") { go(Screen::Search); gtk_entry_set_text(GTK_ENTRY(A.searchEntry), v.c_str()); runSearch(v); }
    else if (k == "page") { A.page = std::stoi(v) - 1; redraw(); }
    else if (k == "title") {
        A.back = {Screen::Loans};
        Book b;
        if (v.rfind("loan", 0) == 0) { size_t n = std::stoul(v.substr(4)); if (n >= 1 && n <= A.loans.size()) b = A.loans[n - 1]; }
        else if (v.rfind("result", 0) == 0) { A.back = {Screen::Search}; size_t n = std::stoul(v.substr(6)); if (n >= 1 && n <= A.results.size()) b = A.results[n - 1]; }
        else b.id = v;
        A.title = b; A.titleLoaded = false;
        A.screen = Screen::Title;
        go(Screen::Title);
    } else if (k == "borrow") {
        onBorrowTap();
    } else if (k == "blue") {
        // Pick the first blue ebook for a query: blue=<query>
        A.back = {Screen::Search};
        auto r = std::make_shared<std::vector<Book>>();
        async<std::vector<Book>>([v]() { std::string e; return A.core->blueEbooks(v, e); },
            [](std::vector<Book> list) {
                A.results = list; A.resultsTotal = (int)list.size(); A.query = "blue";
                std::vector<std::string> ids;
                for (auto& b : list) ids.push_back(b.id);
                auto st = A.core->loanStatuses(ids);
                for (auto& b : list) g_print("blue\t%s\t%s\t%s\t%s\t%s\n", st[b.id].c_str(), b.format.c_str(), b.id.c_str(), b.title.c_str(), b.author.c_str());
            });
    } else if (k == "download") {
        size_t n = std::stoul(v);
        if (n >= 1 && n <= A.loans.size()) startDownload(A.loans[n - 1]);
    }
}

static std::string stepFile(std::string st) {
    for (auto& c : st) if (!isalnum((unsigned char)c) && c != '-') c = '_';
    return st;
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

    const char* dd = getenv("EREOLEN_DATA");
    const char* home = getenv("HOME");
    std::string dataDir = dd ? dd : std::string(home ? home : ".") + "/.local/share/ereolen-kindle";
    static Core core(dataDir);
    A.core = &core;

    // Restore the saved session; else sign in from the environment if given
    // (preview runs inject EREOL_CARD/EREOL_PIN), else show the login screen.
    // Credentials in the environment always mean a fresh sign-in (preview runs).
    bool haveCreds = getenv("EREOL_CARD") && (getenv("EREOL_PIN") || getenv("EREOL_PIN_FILE"));
    if (haveCreds || !core.restoreSession()) {
        const char* c = getenv("EREOL_CARD");
        const char* p = getenv("EREOL_PIN");
        // EREOL_PIN_FILE: read the PIN from a pipe, so it never sits in a file or argv.
        static std::string pinBuf;
        if (!p && getenv("EREOL_PIN_FILE")) {
            FILE* f = fopen(getenv("EREOL_PIN_FILE"), "r");
            char buf[128] = {0};
            if (f && fgets(buf, sizeof buf, f)) { pinBuf = buf; while (!pinBuf.empty() && isspace((unsigned char)pinBuf.back())) pinBuf.pop_back(); p = pinBuf.c_str(); }
            if (f) fclose(f);
        }
        const char* l = getenv("EREOL_LIBRARY");
        if (c && p) {
            std::string err;
            if (!core.login(c, p, l ? l : "odensebib", err)) g_printerr("sign-in failed: %s\n", err.c_str());
        }
    }
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--login-only") { g_print(core.loggedIn() ? "signed in\n" : "not signed in\n"); return core.loggedIn() ? 0 : 1; }

    A.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    // Kindle window manager protocol: application layer, named, with the status bar.
    gtk_window_set_title(GTK_WINDOW(A.window), "L:A_N:application_PC:T_ID:io.github.xdhampus.ereolen");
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
    go(core.loggedIn() ? Screen::Loans : Screen::Login);
    if (!SHOT.dir.empty() && !SHOT.steps.empty()) {
        fs::create_directories(SHOT.dir);
        g_timeout_add(250, shotTick, nullptr);
    }
    gtk_main();
    return 0;
}
