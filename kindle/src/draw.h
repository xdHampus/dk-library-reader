// Drawing primitives and the chrome every screen shares: text, rules,
// buttons, chips, the header, the tab bar, the pager, sheets.
//
// Sizes are in the 1236 px wide Paperwhite 5 layout and go through px() to
// the window's scale. Every tappable thing registers a hit rectangle while it
// is drawn; a tap runs the topmost one.
#pragma once
#include <cairo.h>
#include <pango/pangocairo.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

extern const char* const FONT;

// Chrome heights and the side margin.
constexpr double HEADER = 150, NAV = 150, PAGER = 96, MARGIN = 60;
// The type sizes most text uses: titles of rows and buttons' neighbours,
// body text, details, and small print and section labels.
constexpr double TEXT_L = 34, TEXT_M = 30, TEXT_S = 28, TEXT_XS = 26;
// List rows: a book with its cover (and the compact one for long lists, so
// four fit a page), and a settings row.
constexpr double ROW_BOOK = 270, ROW_BOOK_COMPACT = 236, ROW_SETTING = 104;

double px(double v);

PangoLayout* layout(cairo_t* cr, const std::string& text, double size, bool bold,
                    double width = -1, int maxLines = 1, bool center = false);
// Draws text with its top-left at (x, y). Returns the height used.
double text(cairo_t* cr, double x, double y, const std::string& t, double size, bool bold = false,
            double gray = 0.0, double width = -1, int maxLines = 1, bool center = false);
double textWidth(cairo_t* cr, const std::string& t, double size, bool bold);
void rule(cairo_t* cr, double x, double y, double w, double gray = 0.75);
void roundRect(cairo_t* cr, double x, double y, double w, double h, double r);
void hit(double x, double y, double w, double h, std::function<void()> fn);
// Kindle-style button: filled black (primary) or 3px black outline, rounded.
void button(cairo_t* cr, double x, double y, double w, double h, const std::string& label,
            bool primary, std::function<void()> fn, bool enabled = true);
// A button that fills from the left as a download runs, its label white on
// the filled part. fraction < 0 (size unknown): evenly shaded instead.
// A tap runs fn (cancel), if given.
void progressButton(cairo_t* cr, double x, double y, double w, double h, const std::string& label,
                    double fraction, std::function<void()> fn);
// A rounded chip, filled black when on. Returns its width.
double toggleChip(cairo_t* cr, double x, double y, const std::string& label, bool on, std::function<void()> fn);
// Library-style text tabs under the header; returns the y below their rule.
double textTabs(cairo_t* cr, double y, const std::vector<std::pair<std::string, std::string>>& items,
                const std::string& active, std::function<void(const std::string&)> pick);

enum class Icon { Home, Search, Book, Person, Back, Menu, Check, Prev, Next, Close, Calendar, Globe, Clock, People, Heart, HeartFilled, Trash };
// Stroked icons in a 24-unit box drawn sz wide at (x, y).
void icon(cairo_t* cr, Icon ic, double x, double y, double sz, bool heavy = false);
// A square outlined button holding an icon (the trash beside a sample).
void iconButton(cairo_t* cr, double x, double y, double size, Icon ic, std::function<void()> fn);

// The title bar: a back arrow on pushed screens, ✕ (quit) on main ones.
void header(cairo_t* cr, const std::string& title, bool canGoBack, bool menu = true);
void bottomNav(cairo_t* cr);
// "‹  Page 1 of 3  ›" just above the tab bar, as in the Kindle library.
void pager(cairo_t* cr, int pages);
double contentTop();
double contentBottom();
void centerMessage(cairo_t* cr, const std::string& msg);

// The part of a list on the current page. Clamps A.page into range.
struct PageSpan { int from = 0, to = 0, pages = 0; };
// `per` items to a page.
PageSpan paginate(int count, int per);
// Items of varying height between top and bottom. height[i] is what item i
// takes; need[i] the room it must find on its page (more than its height for
// a heading that must not end a page). An item never starts a page empty-handed:
// one that doesn't fit anywhere still gets a page of its own.
PageSpan paginate(const std::vector<double>& height, const std::vector<double>& need, double top, double bottom);

// A bottom sheet over the page; returns the y where its content starts.
double sheet(cairo_t* cr, double h, std::function<void()> dismiss);
// The panel in A.panel as a sheet: title, text, buttons (first filled).
void drawPanel(cairo_t* cr);
// `text` as a QR code in a size x size square at (x, y).
void qrCode(cairo_t* cr, const std::string& text, double x, double y, double size);
