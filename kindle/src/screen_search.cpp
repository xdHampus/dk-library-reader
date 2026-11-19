// Search: the field with suggestions while typing, recent searches, results,
// e-books only and the library's facet filters.
#include <cstdio>
#include <map>
#include <set>

#include "app.h"
#include "draw.h"
#include "i18n.h"
#include "rows.h"
#include "screens.h"
#include "text.h"

// The library's filters for the current query, and recent searches.
static biblo::json facets = biblo::json::array();
static bool facetsLoaded = false;
static Slot facetsSlot, recentSlot;
static std::vector<std::string> recent;
static guint suggestTimer = 0;  // pending suggestion request while typing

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

void loadPrefs() {
    FILE* f = fopen(prefsPath().c_str(), "r");
    if (!f) return;
    char buf[64] = {0};
    if (fgets(buf, sizeof buf, f)) A.ebooksOnly = std::string(buf).rfind("ebooks=0", 0) != 0;
    fclose(f);
}

void savePrefs() {
    FILE* f = fopen(prefsPath().c_str(), "w");
    if (!f) return;
    fputs(A.ebooksOnly ? "ebooks=1\n" : "ebooks=0\n", f);
    fclose(f);
}

// On a worker: the recent searches, newest first.
static std::vector<std::string> readRecent() {
    std::string e;
    biblo::json r = A.core->call("recent_searches", biblo::json::object(), e);
    std::vector<std::string> out;
    if (r.is_array()) for (const auto& q : r) if (q.is_string()) out.push_back(q);
    return out;
}

static void loadRecent() {
    unsigned g = recentSlot.start();
    async<std::vector<std::string>>([](std::string&) { return readRecent(); },
        [g](std::vector<std::string> r, std::string e) {
            if (!recentSlot.finish(g, e)) return;
            recent = std::move(r);
            redraw();
        });
}

struct SearchResult {
    std::vector<Book> items;
    int total = 0;
    std::vector<std::string> recent;  // now including this search
};

void runSearch(const std::string& q, const std::string& type) {
    A.query = q;
    A.queryType = type;
    A.suggestions.clear();
    if (suggestTimer) { g_source_remove(suggestTimer); suggestTimer = 0; }
    A.results.clear();
    A.page = 0;
    unsigned g = A.searchSlot.start();
    recentSlot.cancel();
    A.status.clear();
    facetsLoaded = false;
    facetsSlot.cancel();
    gtk_entry_set_text(GTK_ENTRY(A.searchEntry), q.c_str());
    redraw();
    biblo::json filters = activeFilters();
    async<SearchResult>(
        [q, filters, type](std::string& err) {
            SearchResult r;
            r.items = A.core->search(q, 0, r.total, err, filters, type);
            r.recent = readRecent();
            return r;
        },
        [g](SearchResult r, std::string err) {
            if (err.empty() && r.items.empty()) err = trf("Nothing found for “%1”.", {A.query});
            if (!A.searchSlot.finish(g, err)) return;
            A.results = std::move(r.items);
            A.resultsTotal = r.total;
            recent = std::move(r.recent);
            redraw();
        });
}

// Typing in the search field asks for suggestions once the typing pauses, like
// the Biblo app's autocomplete. A late answer for older text is dropped.
void onSearchTyped(GtkEditable*, gpointer) {
    if (suggestTimer) { g_source_remove(suggestTimer); suggestTimer = 0; }
    std::string text = gtk_entry_get_text(GTK_ENTRY(A.searchEntry));
    if (text == A.query || text.size() < 2) {
        if (!A.suggestions.empty()) { A.suggestions.clear(); redraw(); }
        return;
    }
    suggestTimer = g_timeout_add(400, +[](gpointer) -> gboolean {
        suggestTimer = 0;
        std::string text = gtk_entry_get_text(GTK_ENTRY(A.searchEntry));
        async<std::vector<Suggestion>>([text](std::string&) { return A.core->suggest(text); },
            [text](std::vector<Suggestion> s, std::string) {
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

void drawSearch(cairo_t* cr) {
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
        open(Screen::Filters);
    }) + px(30);
    if (!A.query.empty() && !A.searchSlot.loading && A.searchSlot.err.empty() && A.status.empty()) {
        std::string n = A.resultsTotal == 1 ? trf("%1 result", {(long long)A.resultsTotal})
                                            : trf("%1 results", {(long long)A.resultsTotal});
        double room = A.W - px(MARGIN) - cx;
        double nw = std::min(room, textWidth(cr, n, TEXT_S, false));
        if (room > px(80)) text(cr, A.W - px(MARGIN) - nw, y + px(16), n, TEXT_S, false, 0.35, nw, 1);
    }
    y += px(84);
    rule(cr, 0, y, A.W, 0.85);
    if (!A.suggestions.empty()) {
        // Suggestions while typing: what it is on the right, tap to search it.
        for (size_t i = 0; i < A.suggestions.size() && y + px(96) <= contentBottom(); ++i) {
            Suggestion s = A.suggestions[i];
            std::string kind = kindLabel(s.kind);
            double kw = textWidth(cr, kind, TEXT_XS, false);
            icon(cr, Icon::Search, px(MARGIN), y + px(26), px(40));
            text(cr, px(MARGIN) + px(70), y + px(26), s.label, TEXT_L, false, 0,
                 A.W - 2 * px(MARGIN) - px(100) - kw, 1);
            text(cr, A.W - px(MARGIN) - kw, y + px(32), kind, TEXT_XS, false, 0.45);
            hit(0, y, A.W, px(96), [s]() { runSearch(s.query, s.type); });
            y += px(96);
            rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
        }
        return;
    }
    if (A.searchSlot.loading) { centerMessage(cr, tr("Searching…")); return; }
    if (A.results.empty()) {
        if (A.query.empty() && !recent.empty()) {
            // Recent searches, tap to run one again.
            text(cr, px(MARGIN), y + px(30), tr("RECENT SEARCHES"), TEXT_XS, true, 0.4);
            y += px(80);
            for (size_t i = 0; i < recent.size() && y + px(96) <= contentBottom(); ++i) {
                std::string q = recent[i];
                icon(cr, Icon::Search, px(MARGIN), y + px(26), px(40));
                text(cr, px(MARGIN) + px(70), y + px(26), q, TEXT_L, false, 0, A.W - 2 * px(MARGIN) - px(70), 1);
                hit(0, y, A.W, px(96), [q]() { runSearch(q); });
                y += px(96);
                rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
            }
            return;
        }
        const std::string& msg = !A.status.empty() ? A.status : A.searchSlot.err;
        centerMessage(cr, msg.empty() ? tr("Search the library by title, author or subject.") : msg);
        return;
    }
    bookList(cr, A.results, y, searchDetail);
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
void drawFilters(cairo_t* cr) {
    header(cr, tr("Filters"), true);
    if (!facetsLoaded) { centerMessage(cr, tr("Loading filters…")); return; }
    struct Chip { std::string label, id, key; bool on; };
    struct Section { std::string label; std::vector<Chip> chips; bool toggle = false; };
    static const std::vector<std::string> order{"canAlwaysBeLoaned", "childrenOrAdults", "fictionNonfiction", "age",
                                                "genreAndForm", "mainLanguages", "creators", "subjects", "year"};
    static const std::map<std::string, std::string> names{
        {"canAlwaysBeLoaned", N_("Only titles that are always available")}, {"childrenOrAdults", N_("Children or adults")},
        {"creators", N_("Author")}, {"fictionNonfiction", N_("Fiction or non-fiction")}, {"genreAndForm", N_("Genre")},
        {"mainLanguages", N_("Language")}, {"subjects", N_("Subjects")}, {"year", N_("Year published")}, {"age", N_("Age")}};
    static const std::map<std::string, std::string> terms{
        {"FICTION", N_("Fiction")}, {"NONFICTION", N_("Non-fiction")}, {"til voksne", N_("For adults")}, {"til børn", N_("For children")}};
    std::vector<Section> sections;
    for (const auto& id : order) {
        for (const auto& f : facets) {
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
            double cw = std::min(w, textWidth(cr, c.label, TEXT_M, false) + px(56));
            if (cx > 0 && cx + cw > w) { lines++; cx = 0; }
            cx += cw + gap;
        }
        return px(70) + lines * (chipH + gap) + px(24);
    };
    // Whole sections per page.
    std::vector<double> heights;
    for (const auto& sec : sections) heights.push_back(height(sec));
    double top = contentTop() + px(20);
    PageSpan span = paginate(heights, heights, top, barY - px(10));
    int pages = span.pages, from = span.from, to = span.to;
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
        text(cr, x, y + px(14), sec.label, TEXT_S, false, 0.4, w, 1);
        double cx = 0, cy = y + px(70);
        for (const auto& c : sec.chips) {
            double cw = std::min(w, textWidth(cr, c.label, TEXT_M, false) + px(56));
            if (cx > 0 && cx + cw > w) { cx = 0; cy += chipH + gap; }
            roundRect(cr, x + cx + px(1.5), cy + px(1.5), cw - px(3), chipH - px(3), px(14));
            cairo_set_source_rgb(cr, 0, 0, 0);
            if (c.on) cairo_fill(cr); else { cairo_set_line_width(cr, px(2)); cairo_stroke(cr); }
            text(cr, x + cx + px(28), cy + px(16), c.label, TEXT_M, false, c.on ? 1 : 0, cw - px(56), 1);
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

void enterSearch() {
    if (!A.searchSlot.loading) loadRecent();  // a running search brings them
}

void enterFilters() {
    if (facetsLoaded) return;
    std::string q = A.query;
    unsigned g = facetsSlot.start();
    async<biblo::json>([q](std::string& e) { return A.core->call("facets", {{"query", q}}, e); },
        [g](biblo::json f, std::string e) {
            if (!facetsSlot.finish(g, e)) return;
            facets = f.is_array() ? f : biblo::json::array();
            facetsLoaded = true;
            redraw();
        });
}
