// Home: Discover, Always available and Categories; a category's shelves;
// "See all" of a shelf and the related lists of a title.
#include <algorithm>

#include "app.h"
#include "covers.h"
#include "draw.h"
#include "i18n.h"
#include "rows.h"
#include "screens.h"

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
        double w = coverWidth(b, h);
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

void openShelf(const Shelf& sh) {
    A.shelf = sh;
    A.shelfSlot.cancel();
    open(Screen::Shelf);
}

void openRelated(const Related& r) {
    A.shelf = Shelf{r.title, {}};
    unsigned g = A.shelfSlot.start();
    open(Screen::Shelf);
    std::string url = r.url;
    async<std::vector<Book>>([url](std::string& e) { return A.core->related(url, e); },
        [g](std::vector<Book> items, std::string e) {
            if (!A.shelfSlot.finish(g, e)) return;
            A.shelf.items = std::move(items);
            redraw();
        });
}

// Shelves of covers from `top`: a title, "See all", a row of covers each.
static void drawShelves(cairo_t* cr, const std::vector<Shelf>& shelves, double top) {
    // Three shelves a page: the covers take what the titles and captions leave.
    double coverH = std::min(px(290), (contentBottom() - top) / 3 - px(60 + CAPTION + 40));
    double shelfH = px(60) + coverH + px(CAPTION + 40);
    PageSpan span = paginate((int)shelves.size(), (int)((contentBottom() - top + 1) / shelfH));
    double y = top;
    for (int i = span.from; i < span.to; ++i) {
        const Shelf& sh = shelves[i];
        text(cr, px(MARGIN), y, sh.title, 38, true, 0, A.W - px(MARGIN) - px(260), 1);
        std::string more = trf("See all (%1)", {(long long)sh.items.size()});
        double mw = textWidth(cr, more, TEXT_S, false);
        text(cr, A.W - px(MARGIN) - mw, y + px(8), more, TEXT_S, false, 0.35);
        Shelf copy = sh;
        hit(A.W - px(MARGIN) - mw - px(20), y - px(10), mw + px(40), px(60), [copy]() { openShelf(copy); });
        y += px(60);
        coverStrip(cr, sh.items, px(MARGIN), y, coverH, px(24));
        y += coverH + px(CAPTION + 40);
    }
    pager(cr, span.pages);
}

void openCategory(const std::string& id, const std::string& title) {
    A.categoryId = id;
    A.categoryTitle = title;
    A.categoryShelves.clear();
    A.categoryLoaded = false;
    open(Screen::Category);
}

void enterCategory() {
    if (A.categoryLoaded) return;
    std::string id = A.categoryId;
    unsigned g = A.categorySlot.start();
    async<std::vector<Shelf>>([id](std::string& e) { return A.core->category(id, e); },
        [g](std::vector<Shelf> shelves, std::string e) {
            if (!A.categorySlot.finish(g, e)) return;
            A.categoryShelves = std::move(shelves);
            A.categoryLoaded = true;
            redraw();
        });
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
    PageSpan span = paginate((int)rows.size(), (int)((contentBottom() - top + gap) / (th + gap)));
    double y = top;
    for (int r = span.from; r < span.to; ++r) {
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
    pager(cr, span.pages);
}

static int homeIndex() { return A.homeSection == "always" ? 1 : A.homeSection == "categories" ? 2 : 0; }

void drawHome(cairo_t* cr) {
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
    const Slot& slot = A.homeSlot[homeIndex()];
    if (!A.homeLoaded[homeIndex()]) { centerMessage(cr, slot.loading ? tr("Loading…") : slot.err); return; }
    if (A.homeSection == "categories") {
        if (A.categories.empty()) { centerMessage(cr, slot.err.empty() ? tr("Nothing here.") : slot.err); return; }
        drawCategoryTiles(cr, y + px(30));
        return;
    }
    const auto& shelves = A.homeSection == "always" ? A.alwaysShelves : A.shelves;
    if (shelves.empty()) { centerMessage(cr, slot.err.empty() ? tr("Nothing on this page right now.") : slot.err); return; }
    drawShelves(cr, shelves, y + px(30));
}

void drawCategory(cairo_t* cr) {
    header(cr, A.categoryTitle, true);
    const Slot& slot = A.categorySlot;
    if (!A.categoryLoaded) { centerMessage(cr, slot.loading ? tr("Loading…") : slot.err); return; }
    if (A.categoryShelves.empty()) { centerMessage(cr, slot.err.empty() ? tr("Nothing in this category yet") : slot.err); return; }
    drawShelves(cr, A.categoryShelves, contentTop() + px(30));
}

void drawShelf(cairo_t* cr) {
    header(cr, A.shelf.title, true);
    const Slot& slot = A.shelfSlot;
    if (A.shelf.items.empty()) { centerMessage(cr, slot.loading ? tr("Loading…") : (slot.err.empty() ? tr("Nothing here.") : slot.err)); return; }
    bookList(cr, A.shelf.items, contentTop() + px(10), searchDetail);
}

// Loads the Home tab that is showing, once.
void loadHomeSection() {
    int i = homeIndex();
    if (A.homeLoaded[i] && !(i == 0 && A.shelves.empty())) return;
    Slot& slot = A.homeSlot[i];
    if (slot.loading) return;  // already on its way
    unsigned g = slot.start();
    if (i == 2) {
        async<std::vector<std::pair<std::string, std::string>>>(
            [](std::string& e) { return A.core->categories(e); },
            [g](auto cats, std::string e) {
                if (!A.homeSlot[2].finish(g, e)) return;
                A.categories = std::move(cats);
                A.homeLoaded[2] = true;
                redraw();
            });
        return;
    }
    async<std::vector<Shelf>>(
        [i](std::string& e) { return i == 1 ? A.core->alwaysAvailable(e) : A.core->frontPage(e); },
        [i, g](std::vector<Shelf> shelves, std::string e) {
            if (!A.homeSlot[i].finish(g, e)) return;
            (i == 1 ? A.alwaysShelves : A.shelves) = std::move(shelves);
            A.homeLoaded[i] = true;
            redraw();
        });
}
