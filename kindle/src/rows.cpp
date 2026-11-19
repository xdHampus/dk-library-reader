#include "rows.h"

#include <algorithm>

#include "app.h"
#include "covers.h"
#include "draw.h"
#include "i18n.h"
#include "screens.h"
#include "text.h"

std::string formatList(const Book& b) {
    std::string out;
    for (const auto& f : b.formats) out += (out.empty() ? "" : " · ") + formatName(f);
    return out;
}

// A list row in the Kindle library's list view: cover, title, author, detail lines.
// `compact`: a shorter row for long lists (search, shelves), so four fit a page.
double bookRow(cairo_t* cr, const Book& b, double y, const std::string& detail,
               const std::string& action, std::function<void()> onAction, bool compact,
               std::function<void(double, double, double, double)> drawAction) {
    double rowH = compact ? px(ROW_BOOK_COMPACT) : px(ROW_BOOK), cw = compact ? px(132) : px(150), ch = compact ? px(198) : px(225);
    double x = px(MARGIN);
    cover(cr, b, x, y + (rowH - ch) / 2, cw, ch);
    double tx = x + cw + px(40);
    double btnW = action.empty() && !drawAction ? 0 : px(240);
    double tw = A.W - tx - px(MARGIN) - (btnW ? btnW + px(30) : 0);
    double ty = y + (compact ? px(20) : px(28));
    ty += text(cr, tx, ty, b.title, compact ? 36 : 38, true, 0, tw, compact ? 1 : 2) + px(6);
    if (!b.author.empty()) ty += text(cr, tx, ty, b.author, 32, false, 0.15, tw, 1) + px(10);
    if (!detail.empty()) text(cr, tx, ty, detail, TEXT_S, false, 0.35, tw, 2);
    Book copy = b;
    hit(x, y, A.W - 2 * px(MARGIN) - (btnW ? btnW + px(30) : 0), rowH, [copy]() { openTitle(copy); });
    if (btnW > 0) {
        double bx = A.W - px(MARGIN) - btnW, by = y + (rowH - px(84)) / 2;
        if (drawAction) drawAction(bx, by, btnW, px(84));
        else if (onAction) button(cr, bx, by, btnW, px(84), action, false, onAction);
        else text(cr, bx, by + px(22), action, TEXT_M, false, 0.35, btnW, 1);
    }
    rule(cr, px(MARGIN), y + rowH, A.W - 2 * px(MARGIN), 0.85);
    return rowH;
}

int rowsPerPage(double top, double rowH) { return std::max(1, (int)((contentBottom() - top) / px(rowH + 2))); }

// Rows of books, paged.
void bookList(cairo_t* cr, const std::vector<Book>& list, double y,
              std::function<std::string(const Book&)> detail) {
    PageSpan span = paginate((int)list.size(), rowsPerPage(y, ROW_BOOK_COMPACT));
    for (int i = span.from; i < span.to; ++i)
        y += bookRow(cr, list[i], y, detail(list[i]), "", nullptr, true);
    pager(cr, span.pages);
}

std::string searchDetail(const Book& b) {
    std::string d = b.year;
    std::string f = formatList(b);
    if (!f.empty()) d += (d.empty() ? "" : " · ") + f;
    if (b.blue) d += " · " + tr("Always available");
    return d;
}

Row header_(const std::string& t) { Row r; r.kind = Row::Header; r.label = t; return r; }
Row setting(const std::string& label, const std::string& value, std::function<void()> fn,
            const std::string& sub) {
    Row r; r.label = label; r.value = value; r.fn = std::move(fn); r.sub = sub; return r;
}
Row buttonRow(const std::string& label, std::function<void()> fn, bool primary) {
    Row r; r.kind = Row::Button; r.label = label; r.fn = std::move(fn); r.primary = primary; return r;
}
Row banner(const std::string& label, const std::string& sub) {
    Row r; r.kind = Row::Banner; r.label = label; r.sub = sub; return r;
}
Row note(const std::string& t) { Row r; r.kind = Row::Note; r.label = t; return r; }

static double rowHeight(const Row& r) {
    switch (r.kind) {
    case Row::Header: return px(66);
    case Row::Setting: return r.sub.empty() ? px(ROW_SETTING) : px(ROW_SETTING + 30);
    case Row::Button: return px(140);
    case Row::Banner: return px(150);
    case Row::Note: return px(96);
    }
    return px(ROW_SETTING);
}

// A rounded, outlined box with a bold line and a quiet one: unpaid fees.
void drawBanner(cairo_t* cr, double y, const std::string& label, const std::string& sub) {
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), h = px(120);
    roundRect(cr, x, y + px(10), w, h, px(14));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(4));
    cairo_stroke(cr);
    text(cr, x + px(30), y + px(28), label, TEXT_L, true, 0, w - px(60), 1);
    if (!sub.empty()) text(cr, x + px(30), y + px(76), sub, TEXT_S, false, 0.3, w - px(60), 1);
}

void drawRows(cairo_t* cr, const std::vector<Row>& rows, double top) {
    // Break into pages; a header never ends a page.
    std::vector<double> heights, need;
    for (size_t i = 0; i < rows.size(); ++i) {
        heights.push_back(rowHeight(rows[i]));
        need.push_back(heights[i] + (rows[i].kind == Row::Header && i + 1 < rows.size() ? rowHeight(rows[i + 1]) : 0));
    }
    PageSpan span = paginate(heights, need, top, contentBottom());
    int pages = span.pages;
    size_t from = span.from, to = span.to;
    double y = top;
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    for (size_t i = from; i < to; ++i) {
        const Row& r = rows[i];
        double h = rowHeight(r);
        switch (r.kind) {
        case Row::Header: {
            gchar* up = g_utf8_strup(r.label.c_str(), -1);
            text(cr, x, y + px(24), up, TEXT_XS, true, 0.4, w, 1);
            g_free(up);
            break;
        }
        case Row::Setting: {
            std::string value = r.value;
            bool chevron = value.empty() && r.fn;
            double vw = value.empty() ? (chevron ? px(50) : 0) : std::min(w * 0.55, textWidth(cr, value, 32, false));
            text(cr, x, y + px(30), r.label, TEXT_L, true, 0, w - vw - px(30), 1);
            if (!r.sub.empty()) text(cr, x, y + px(80), r.sub, TEXT_XS, false, 0.4, w - vw - px(30), 1);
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
            text(cr, x, y + px(20), r.label, TEXT_XS, false, 0.4, w, 3);
            break;
        }
        y += h;
    }
    pager(cr, pages);
}
