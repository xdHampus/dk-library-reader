// Lists: book rows in the Kindle library's list view, and settings-style
// rows (headings, settings, buttons, banners, notes), paged when they don't fit.
#pragma once
#include <cairo.h>

#include <functional>
#include <string>
#include <vector>

#include "core.h"
#include "draw.h"

// "E-book · Audiobook".
std::string formatList(const Book& b);
// Year, formats and "Always available": the detail line of a search result.
std::string searchDetail(const Book& b);

// A list row: cover, title, author, detail lines and an optional action
// (a button, or quiet text when onAction is empty). `compact`: a shorter row
// for long lists (search, shelves). Returns its height.
double bookRow(cairo_t* cr, const Book& b, double y, const std::string& detail,
               const std::string& action, std::function<void()> onAction, bool compact = false,
               std::function<void(double, double, double, double)> drawAction = {});
// How many rows of rowH fit between top and the pager.
int rowsPerPage(double top, double rowH = ROW_BOOK + 2);
// Compact rows of books, paged.
void bookList(cairo_t* cr, const std::vector<Book>& list, double y, std::function<std::string(const Book&)> detail);

struct Row {
    enum Kind { Header, Setting, Button, Banner, Note } kind = Setting;
    std::string label, value, sub;
    std::function<void()> fn;
    bool primary = false;
};
Row header_(const std::string& t);
Row setting(const std::string& label, const std::string& value, std::function<void()> fn = nullptr,
            const std::string& sub = "");
Row buttonRow(const std::string& label, std::function<void()> fn, bool primary = false);
Row banner(const std::string& label, const std::string& sub);
Row note(const std::string& t);
// A page of rows in the Kindle Settings style; a heading never ends a page.
void drawRows(cairo_t* cr, const std::vector<Row>& rows, double top);
// A rounded, outlined box with a bold line and a quiet one: unpaid fees.
void drawBanner(cairo_t* cr, double y, const std::string& label, const std::string& sub);
