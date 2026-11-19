// Book covers: downloaded on the cover pool, kept in greyscale as the device
// shows them, drawn bottom-aligned in the box they are given.
#pragma once
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <list>
#include <map>
#include <set>
#include <string>
#include <tuple>

struct Book;

// Drawing needs each cover at the size of the place it goes; scaling with
// GDK_INTERP_HYPER is slow, so every size is scaled once and kept. Both the
// full-size pictures and the scaled copies are capped (least recently used
// goes first); an evicted full-size picture is decoded again from the cover
// file on disk when a new size needs it.
class CoverCache {
public:
    CoverCache() = default;
    CoverCache(const CoverCache&) = delete;
    CoverCache& operator=(const CoverCache&) = delete;
    ~CoverCache();
    // Takes ownership of `grey`, the full-size cover read from `path`.
    void add(const std::string& id, const std::string& path, GdkPixbuf* grey);
    // Natural size of a known cover.
    bool size(const std::string& id, int& w, int& h) const;
    // The cover scaled to w x h, or nullptr if it isn't known; owned by the cache.
    GdkPixbuf* scaled(const std::string& id, int w, int h);
    // Marks the download started; false if it already was.
    bool request(const std::string& id) { return requested_.insert(id).second; }

private:
    struct Entry { std::string path; int w = 0, h = 0; GdkPixbuf* full = nullptr; };
    using Key = std::tuple<std::string, int, int>;
    GdkPixbuf* full(const std::string& id, Entry& e);
    static constexpr size_t kMaxFull = 24, kMaxScaled = 160;
    std::map<std::string, Entry> entries_;
    std::set<std::string> requested_;
    std::list<std::string> fullLru_;  // ids holding a full-size pixbuf, most recent first
    std::list<std::pair<Key, GdkPixbuf*>> scaledLru_;
    std::map<Key, std::list<std::pair<Key, GdkPixbuf*>>::iterator> scaledIndex_;
};

// Starts the download of a book's cover once.
void requestCover(const Book& b);
// The width of a cover drawn h tall at its own proportions (2:3 until it is
// in), never wider than 3:2.
double coverWidth(const Book& b, double h);
// Draws a cover fitted into (w x h), bottom-aligned like the Kindle library
// grid; a grey box with the title until it has arrived.
void cover(cairo_t* cr, const Book& b, double x, double y, double w, double h);
