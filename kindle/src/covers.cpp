#include "covers.h"

#include <algorithm>

#include "app.h"
#include "draw.h"

// Loads a cover file as the device shows it: greyscale.
static GdkPixbuf* loadGreyCover(const std::string& path) {
    GError* e = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &e);
    if (!pb) { if (e) g_error_free(e); return nullptr; }
    gdk_pixbuf_saturate_and_pixelate(pb, pb, 0.0, FALSE);
    return pb;
}

CoverCache::~CoverCache() {
    for (auto& [id, e] : entries_) if (e.full) g_object_unref(e.full);
    for (auto& [k, pb] : scaledLru_) g_object_unref(pb);
}

void CoverCache::add(const std::string& id, const std::string& path, GdkPixbuf* grey) {
    Entry& e = entries_[id];
    if (e.full) { g_object_unref(e.full); fullLru_.remove(id); }
    e.path = path;
    e.w = gdk_pixbuf_get_width(grey);
    e.h = gdk_pixbuf_get_height(grey);
    e.full = grey;
    fullLru_.push_front(id);
    while (fullLru_.size() > kMaxFull) {
        Entry& old = entries_[fullLru_.back()];
        g_object_unref(old.full);
        old.full = nullptr;
        fullLru_.pop_back();
    }
}

bool CoverCache::size(const std::string& id, int& w, int& h) const {
    auto it = entries_.find(id);
    if (it == entries_.end()) return false;
    w = it->second.w;
    h = it->second.h;
    return true;
}

GdkPixbuf* CoverCache::full(const std::string& id, Entry& e) {
    if (e.full) {
        fullLru_.remove(id);
        fullLru_.push_front(id);
        return e.full;
    }
    GdkPixbuf* pb = loadGreyCover(e.path);
    if (!pb) return nullptr;
    std::string path = e.path;
    add(id, path, pb);
    return pb;
}

GdkPixbuf* CoverCache::scaled(const std::string& id, int w, int h) {
    auto ent = entries_.find(id);
    if (ent == entries_.end()) return nullptr;
    Key k{id, w, h};
    if (auto it = scaledIndex_.find(k); it != scaledIndex_.end()) {
        scaledLru_.splice(scaledLru_.begin(), scaledLru_, it->second);
        return it->second->second;
    }
    GdkPixbuf* src = full(id, ent->second);
    if (!src) return nullptr;
    GdkPixbuf* sc = gdk_pixbuf_scale_simple(src, w, h, GDK_INTERP_HYPER);
    if (!sc) return nullptr;
    scaledLru_.push_front({k, sc});
    scaledIndex_[k] = scaledLru_.begin();
    while (scaledLru_.size() > kMaxScaled) {
        g_object_unref(scaledLru_.back().second);
        scaledIndex_.erase(scaledLru_.back().first);
        scaledLru_.pop_back();
    }
    return sc;
}

struct CoverFile {
    std::string path;
    GdkPixbuf* grey = nullptr;  // decoded on the worker; gdk-pixbuf needs no GDK lock
};

void requestCover(const Book& b) {
    if (b.coverUrl.empty() || !A.covers.request(b.id)) return;
    Book copy = b;
    async<CoverFile>([copy](std::string&) {
        CoverFile f;
        f.path = A.core->coverPath(copy);
        if (!f.path.empty()) f.grey = loadGreyCover(f.path);
        return f;
    }, [id = b.id](CoverFile f, std::string) {
        if (!f.grey) return;
        A.covers.add(id, f.path, f.grey);
        redraw();
    }, bg::covers());
}

// The width of a cover drawn h tall at its own proportions (2:3 until it is
// in), never wider than 3:2.
double coverWidth(const Book& b, double h) {
    int iw, ih;
    if (!A.covers.size(b.id, iw, ih) || ih <= 0) return h * 2 / 3;
    return std::min(h * 1.5, h * iw / ih);
}

// Draws a cover fitted into (w x h), bottom-aligned like the Kindle library grid.
void cover(cairo_t* cr, const Book& b, double x, double y, double w, double h) {
    requestCover(b);
    int iwi = 0, ihi = 0;
    GdkPixbuf* sc = nullptr;
    double dw = 0, dh = 0, dx = 0, dy = 0;
    if (A.covers.size(b.id, iwi, ihi) && iwi > 0 && ihi > 0) {
        double iw = iwi, ih = ihi;
        double k = std::min(w / iw, h / ih);
        dw = iw * k, dh = ih * k;
        dx = x + (w - dw) / 2, dy = y + (h - dh);
        sc = A.covers.scaled(b.id, std::max(1, (int)dw), std::max(1, (int)dh));
    }
    if (!sc) {
        cairo_set_source_rgb(cr, 0.93, 0.93, 0.93);
        cairo_rectangle(cr, x, y, w, h);
        cairo_fill(cr);
        text(cr, x + px(12), y + px(12), b.title, 24, true, 0.3, w - px(24), 4);
        return;
    }
    gdk_cairo_set_source_pixbuf(cr, sc, dx, dy);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, dx + 0.5, dy + 0.5, dw - 1, dh - 1);
    cairo_stroke(cr);
}
