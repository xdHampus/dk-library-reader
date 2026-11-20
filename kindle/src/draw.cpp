#include "draw.h"

#include <algorithm>
#include <cmath>
#include <sstream>

#include <qrcodegen/qrcodegen.hpp>

#include "app.h"
#include "i18n.h"

const char* const FONT = "Amazon Ember,Inter,Noto Sans,DejaVu Sans";

double px(double v) { return v * A.s; }

PangoLayout* layout(cairo_t* cr, const std::string& text, double size, bool bold,
                    double width, int maxLines, bool center) {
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
double text(cairo_t* cr, double x, double y, const std::string& t, double size, bool bold,
            double gray, double width, int maxLines, bool center) {
    PangoLayout* l = layout(cr, t, size, bold, width, maxLines, center);
    cairo_set_source_rgb(cr, gray, gray, gray);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return h;
}

double textWidth(cairo_t* cr, const std::string& t, double size, bool bold) {
    PangoLayout* l = layout(cr, t, size, bold);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return w;
}

void rule(cairo_t* cr, double x, double y, double w, double gray) {
    cairo_set_source_rgb(cr, gray, gray, gray);
    cairo_rectangle(cr, x, y, w, std::max(1.0, px(2)));
    cairo_fill(cr);
}

void roundRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

void hit(double x, double y, double w, double h, std::function<void()> fn) {
    A.hits.push_back({x, y, w, h, std::move(fn)});
}

// Kindle-style button: filled black (primary) or 3px black outline, rounded.
void button(cairo_t* cr, double x, double y, double w, double h, const std::string& label,
            bool primary, std::function<void()> fn, bool enabled) {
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
    PangoLayout* l = layout(cr, label, TEXT_L, true, w - px(20), 1, true);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    double g = primary && enabled ? 1.0 : (enabled ? 0.0 : 0.6);
    cairo_set_source_rgb(cr, g, g, g);
    cairo_move_to(cr, x + px(10), y + (h - lh) / 2);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    if (enabled && fn) hit(x, y, w, h, fn);
}

void progressButton(cairo_t* cr, double x, double y, double w, double h, const std::string& label,
                    double fraction, std::function<void()> fn) {
    PangoLayout* l = layout(cr, label, TEXT_L, true, w - px(20), 1, true);
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    auto drawLabel = [&](double g) {
        cairo_set_source_rgb(cr, g, g, g);
        cairo_move_to(cr, x + px(10), y + (h - lh) / 2);
        pango_cairo_show_layout(cr, l);
    };
    cairo_save(cr);
    roundRect(cr, x, y, w, h, px(12));
    cairo_clip(cr);
    if (fraction < 0) {
        cairo_set_source_rgb(cr, 0.88, 0.88, 0.88);
        cairo_paint(cr);
        drawLabel(0);
    } else {
        double fw = w * std::clamp(fraction, 0.0, 1.0);
        drawLabel(0);
        cairo_rectangle(cr, x, y, fw, h);
        cairo_clip(cr);
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
        drawLabel(1);
    }
    cairo_restore(cr);
    g_object_unref(l);
    roundRect(cr, x, y, w, h, px(12));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    if (fn) hit(x, y, w, h, fn);
}

void iconButton(cairo_t* cr, double x, double y, double size, Icon ic, std::function<void()> fn) {
    roundRect(cr, x, y, size, size, px(12));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    double is = size * 0.48;
    icon(cr, ic, x + (size - is) / 2, y + (size - is) / 2, is, true);
    if (fn) hit(x, y, size, size, fn);
}

void header(cairo_t* cr, const std::string& title, bool canGoBack, bool menu) {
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
        A.screen == Screen::Help || A.screen == Screen::TitleMore || A.screen == Screen::Downloads)
        return A.back.empty() ? Screen::Home : A.back.front();
    return A.screen;
}

void bottomNav(cairo_t* cr) {
    double y = A.H - px(NAV);
    rule(cr, 0, y, A.W, 0.8);
    struct Tab { Icon ic; const char* label; Screen sc; };
    Tab tabs[] = {{Icon::Home, N_("Home"), Screen::Home}, {Icon::Search, N_("Search"), Screen::Search},
                  {Icon::Book, N_("My Loans"), Screen::Loans}, {Icon::Person, N_("Account"), Screen::Account}};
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
        double lw = textWidth(cr, label, TEXT_S, sel);
        text(cr, cx - lw / 2, y + px(88), label, TEXT_S, sel);
        Screen target = tabs[i].sc;
        hit(tw * i, y, tw, px(NAV), [target]() { A.back.clear(); go(target); });
    }
}

// "‹  Page 1 of 3  ›" just above the tab bar, as in the Kindle library.
void pager(cairo_t* cr, int pages) {
    if (pages <= 1) return;
    double y = A.H - px(NAV) - px(PAGER);
    std::string label = trf("Page %1 of %2", {(long long)A.page + 1, (long long)pages});
    double lw = textWidth(cr, label, TEXT_M, false);
    text(cr, (A.W - lw) / 2, y + px(28), label, TEXT_M);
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

double contentTop() { return px(HEADER); }
double contentBottom() { return A.H - px(NAV) - px(PAGER); }

static PageSpan span(int count, int pages, const std::vector<int>& starts) {
    A.page = std::clamp(A.page, 0, std::max(0, pages - 1));
    PageSpan p;
    p.pages = pages;
    if (pages == 0) return p;
    p.from = starts[A.page];
    p.to = A.page + 1 < pages ? starts[A.page + 1] : count;
    return p;
}

PageSpan paginate(int count, int per) {
    per = std::max(1, per);
    int pages = (count + per - 1) / per;
    std::vector<int> starts;
    for (int i = 0; i < pages; ++i) starts.push_back(i * per);
    return span(count, pages, starts);
}

PageSpan paginate(const std::vector<double>& height, const std::vector<double>& need, double top, double bottom) {
    std::vector<int> starts{0};
    double y = top;
    for (size_t i = 0; i < height.size(); ++i) {
        if (y + need[i] > bottom && (int)i > starts.back()) { starts.push_back((int)i); y = top; }
        y += height[i];
    }
    return span((int)height.size(), (int)starts.size(), starts);
}

void centerMessage(cairo_t* cr, const std::string& msg) {
    double y = (contentTop() + contentBottom()) / 2 - px(40);
    text(cr, px(MARGIN), y, msg, TEXT_L, false, 0.35, A.W - 2 * px(MARGIN), 3, true);
}

// Library-style text tabs under the header; returns the y below their rule.
double textTabs(cairo_t* cr, double y, const std::vector<std::pair<std::string, std::string>>& items,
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

// A rounded chip: filled black when on.
double toggleChip(cairo_t* cr, double x, double y, const std::string& label, bool on, std::function<void()> fn) {
    double w = textWidth(cr, label, TEXT_S, true) + px(48), h = px(64);
    roundRect(cr, x, y, w, h, px(32));
    cairo_set_source_rgb(cr, 0, 0, 0);
    if (on) cairo_fill(cr);
    else { cairo_set_line_width(cr, px(3)); cairo_stroke(cr); }
    double g = on ? 1.0 : 0.0;
    text(cr, x + px(24), y + px(14), label, TEXT_S, true, g);
    hit(x, y - px(10), w, h + px(20), fn);
    return w;
}

// A bottom sheet, like the Biblo app's: the page behind is cleared (header
// and tab bar stay, inert), the sheet sits on the tab bar with rounded top
// corners and a grab handle. A tap in the cleared space runs `dismiss`.
// Returns the y where the sheet's content starts.
double sheet(cairo_t* cr, double h, std::function<void()> dismiss) {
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

// `text` as a QR code in a size x size square, with its quiet zone: black
// modules on white, each a whole number of pixels so the code stays sharp.
void qrCode(cairo_t* cr, const std::string& text, double x, double y, double size) {
    using qrcodegen::QrCode;
    QrCode qr = QrCode::encodeText(text.c_str(), QrCode::Ecc::MEDIUM);
    int n = qr.getSize(), quiet = 4;
    double module = std::floor(size / (n + 2 * quiet));
    if (module < 1) return;
    double side = module * (n + 2 * quiet);
    x = std::round(x + (size - side) / 2);
    y = std::round(y + (size - side) / 2);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_rectangle(cr, x, y, side, side);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    for (int row = 0; row < n; ++row)
        for (int col = 0; col < n; ++col)
            if (qr.getModule(col, row))
                cairo_rectangle(cr, x + (col + quiet) * module, y + (row + quiet) * module, module, module);
    cairo_fill(cr);
}

// An explanation or a confirmation, as a sheet: title, text, buttons (first filled).
void drawPanel(cairo_t* cr) {
    double w = A.W - 2 * px(MARGIN), x = px(MARGIN);
    PangoLayout* l = layout(cr, A.panel.body, TEXT_M, false, w, 30);
    int bw, bh;
    pango_layout_get_pixel_size(l, &bw, &bh);
    g_object_unref(l);
    double qrSize = A.panel.qr.empty() ? 0 : std::min(w, px(520));
    double h = px(56 + 100) + bh + px(40) + (qrSize > 0 ? qrSize + px(40) : 0) + A.panel.actions.size() * px(120) + px(30);
    // Tapping beside it is the last choice (Cancel, or OK when there is one).
    std::function<void()> last;
    if (!A.panel.actions.empty()) {
        auto fn = A.panel.actions.back().second;
        if (A.panel.actions.size() > 1 || !fn) last = [fn]() { A.panel.open = false; if (fn) fn(); };
    }
    double y = sheet(cr, h, last);
    y += text(cr, x, y, A.panel.title, 36, true, 0, w, 2, true) + px(28);
    y += text(cr, x, y, A.panel.body, TEXT_M, false, 0.15, w, 30) + px(40);
    if (qrSize > 0) {
        qrCode(cr, A.panel.qr, x + (w - qrSize) / 2, y, qrSize);
        y += qrSize + px(40);
    }
    for (size_t i = 0; i < A.panel.actions.size(); ++i) {
        auto fn = A.panel.actions[i].second;
        button(cr, x, y, w, px(100), A.panel.actions[i].first, i == 0,
               [fn]() { A.panel.open = false; if (fn) fn(); redraw(); });
        y += px(120);
    }
}
