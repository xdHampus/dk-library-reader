// A title: cover, formats, where you stand, the actions, facts and blurb;
// its editions; samples; borrowing and reserving, with the whose-card sheet.
#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>

#include "app.h"
#include "covers.h"
#include "draw.h"
#include "i18n.h"
#include "rows.h"
#include "screens.h"
#include "text.h"

namespace fs = std::filesystem;

// Samples, by work id: "downloading" or "done".
static std::map<std::string, std::string> sampleState;

void openTitle(const Book& b) {
    A.title = b;
    A.titleLoaded = false;
    open(Screen::Title);
}

void enterTitle() {
    std::string id = A.title.id;
    unsigned g = A.titleSlot.start();
    async<std::optional<Book>>([id](std::string& e) { return A.core->work(id, e); },
        [g](std::optional<Book> b, std::string e) {
            if (!A.titleSlot.finish(g, e)) return;
            if (b) {
                Book keep = A.title;
                A.title = *b;
                if (A.title.coverUrl.empty()) A.title.coverUrl = keep.coverUrl;
            }
            A.titleLoaded = true;
            redraw();
        });
}

std::vector<Related> shownRelated(const Book& b) {
    std::vector<Related> out;
    for (const auto& r : b.related)
        if (r.type == "AUTHOR" || r.type == "SERIES" || r.type == "RECOMMENDATION") out.push_back(r);
    return out;
}

// Reloads the open title so it shows its new state, then shows `msg` on it
// if it is still the title on screen.
static void reloadTitle(const std::string& msg) {
    std::string id = A.title.id;
    unsigned g = A.titleSlot.start();
    async<std::optional<Book>>([id](std::string& e) { return A.core->work(id, e); },
        [g, id, msg](std::optional<Book> b, std::string) {
            // A failed reload keeps the page as it was; the action itself worked.
            if (!A.titleSlot.finish(g, "")) return;
            if (b) { Book keep = A.title; A.title = *b; if (A.title.coverUrl.empty()) A.title.coverUrl = keep.coverUrl; }
            if (A.screen == Screen::Title && A.title.id == id) A.status = msg;
            redraw();
        });
}

void afterAccountChange(const std::string& err, const std::string& ok) {
    A.busy = false;
    A.loansLoaded = false;
    A.accountLoaded = false;
    if (!err.empty()) { A.status = err; redraw(); return; }
    reloadTitle(ok);
}

static void borrowAs(const std::string& accountId) {
    A.busy = true;
    A.status.clear();
    std::string id = A.title.id;
    redraw();
    async<bool>([id, accountId](std::string& e) { return A.core->borrow(id, accountId, e); },
                [](bool, std::string err) { afterAccountChange(err, tr("Borrowed. It's on My Loans.")); });
}

static void reserveAs(const std::string& accountId) {
    A.busy = true;
    std::string id = A.title.id;
    redraw();
    async<bool>([id, accountId](std::string& e) { return A.core->reserve(id, accountId, e); },
                [](bool, std::string err) { afterAccountChange(err, tr("Reserved. You'll get it when it's your turn.")); });
}

// On a shared device, ask whose card to use; with one person, just go.
static void chooseThen(bool reserve) {
    if (!shared()) { reserve ? reserveAs("") : borrowAs(""); return; }
    A.chooser = {};
    A.chooser.reserve = reserve;
    auto people = A.people;
    unsigned g = A.chooserSlot.start();
    async<std::vector<App::Choice>>([people](std::string&) {
        std::vector<App::Choice> out;
        for (const auto& p : people) {
            std::string e;
            AccountInfo a = A.core->account(e, p.id);
            out.push_back({p, trf("%1 of %2 loans used", {(long long)a.ebookLoansUsed, (long long)a.ebookLoansMax})});
        }
        return out;
    }, [g](std::vector<App::Choice> opts, std::string e) {
        if (!A.chooserSlot.finish(g, e) || A.screen != Screen::Title) return;
        if (!e.empty()) { A.status = e; redraw(); return; }
        A.chooser.options = opts;
        A.chooser.open = true;
        redraw();
    });
}

static void needSignIn() { open(Screen::Login); }

void doBorrow() {
    if (!A.signedIn) { needSignIn(); return; }
    chooseThen(false);
}

void doReserve() {
    if (!A.signedIn) { needSignIn(); return; }
    chooseThen(true);
}

void doFavorite() {
    if (!A.signedIn) { needSignIn(); return; }
    bool on = !A.title.favorite;
    A.title.favorite = on;
    std::string id = A.title.id;
    redraw();
    async<bool>([id, on](std::string& e) { return A.core->setFavorite(id, on, e); },
                [id, on](bool, std::string err) {
                    if (err.empty()) return;
                    if (A.title.id == id) A.title.favorite = !on;
                    if (A.screen == Screen::Title) { A.status = err; redraw(); }
                });
}

static std::string docsDir() {
    const char* d = getenv("BIBLO_DOCUMENTS");
    return d ? d : A.core->dataDir() + "/documents";
}

static bool sampleOnKindle(const Book& b) {
    std::string base = docsDir() + "/" + sampleBase(b);
    std::error_code ec;
    return fs::exists(base + ".azw3", ec) || fs::exists(base + ".epub", ec);
}

// Runs $BIBLO_CONVERT (a command, possibly with arguments) on `epub`, writing
// into `outDir`; its stderr goes to `log`. No shell: the paths come from
// titles and must not be interpreted.
static bool convertSample(const char* conv, const std::string& epub, const std::string& outDir, const std::string& log) {
    gint argc = 0;
    gchar** cmd = nullptr;
    if (!g_shell_parse_argv(conv, &argc, &cmd, nullptr)) return false;
    std::vector<gchar*> argv(cmd, cmd + argc);
    std::string noPush = "--no-push", outFlag = "--out-dir";
    argv.push_back(noPush.data());
    argv.push_back(outFlag.data());
    argv.push_back(const_cast<gchar*>(outDir.c_str()));
    argv.push_back(const_cast<gchar*>(epub.c_str()));
    argv.push_back(nullptr);
    gchar* errText = nullptr;
    gint status = -1;
    GError* e = nullptr;
    bool ran = g_spawn_sync(nullptr, argv.data(), nullptr,
                            GSpawnFlags(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL),
                            nullptr, nullptr, nullptr, &errText, &status, &e);
    g_strfreev(cmd);
    if (FILE* f = fopen(log.c_str(), "w")) {
        fputs(ran ? (errText ? errText : "") : (e ? e->message : "spawn failed"), f);
        fclose(f);
    }
    g_free(errText);
    if (e) g_error_free(e);
    return ran && g_spawn_check_exit_status(status, nullptr);
}

// Download the free sample (a plain EPUB), make it Kindle-readable with
// $BIBLO_CONVERT if there is one, and put it in the documents folder.
void getSample(const Book& b) {
    sampleState[b.id] = "downloading";
    A.status.clear();
    redraw();
    Book copy = b;
    std::string docs = docsDir();
    const char* convEnv = getenv("BIBLO_CONVERT");
    std::string conv = convEnv ? convEnv : "";
    async<std::pair<std::string, std::string>>([copy, docs, conv](std::string&) -> std::pair<std::string, std::string> {
        std::string err;
        biblo::json r = A.core->call("sample", {{"id", copy.id}}, err);
        if (r.is_null()) return {"error", err};
        auto pathIt = r.find("path");
        std::string epub = pathIt != r.end() && pathIt->is_string() ? pathIt->get<std::string>() : "";
        std::string base = sampleBase(copy);
        std::error_code ec;
        fs::create_directories(docs, ec);
        if (!conv.empty()) {
            std::string tmp = A.core->dataDir() + "/tmp", out = tmp + "/conv";
            fs::remove_all(out, ec);
            fs::create_directories(out, ec);
            if (convertSample(conv.c_str(), epub, out, tmp + "/convert.log"))
                for (fs::directory_iterator it(out, ec), end; !ec && it != end; it.increment(ec))
                    if (it->path().extension() == ".azw3") {
                        fs::rename(it->path(), docs + "/" + base + ".azw3", ec);
                        if (!ec) return {"kindle", ""};
                        break;
                    }
            return {"error", tr("Couldn't convert the sample for the Kindle (see convert.log)")};
        }
        std::string dest = docs + "/" + base + ".epub";
        fs::copy_file(epub, dest, fs::copy_options::overwrite_existing, ec);
        if (ec) return {"error", trf("Couldn't save the sample: %1", {ec.message()})};
        return {"epub", dest};
    }, [id = b.id](std::pair<std::string, std::string> r, std::string err) {
        if (!err.empty()) r = {"error", err};
        if (r.first == "error") sampleState.erase(id);
        else sampleState[id] = "done";
        // The notice belongs to this title's page; elsewhere the state shows on return.
        if (A.screen != Screen::Title || A.title.id != id) { redraw(); return; }
        A.status = r.first == "error" ? r.second
                 : r.first == "kindle" ? tr("The sample is in your Kindle library.")
                                       : tr("Sample saved as EPUB in documents/ (no Kindle converter installed).");
        redraw();
    });
}

void openEditions() { open(Screen::Editions); }

void drawTitle(cairo_t* cr) {
    header(cr, "", true, false);
    const Book& b = A.title;
    // Want to read: the heart, top right, like the Biblo app.
    if (A.signedIn && A.titleLoaded) {
        icon(cr, b.favorite ? Icon::HeartFilled : Icon::Heart, A.W - px(104), px(HEADER / 2 - 28), px(56), true);
        hit(A.W - px(150), 0, px(150), px(HEADER), doFavorite);
    }
    double x = px(MARGIN), bw = A.W - 2 * px(MARGIN);
    int pages = A.titleLoaded ? 2 : 1;
    A.page = std::min(A.page, pages - 1);
    std::vector<Related> rel = shownRelated(b);

    if (A.page == 1) {
        // Page 2: the whole blurb, the details, editions and related lists.
        double y = contentTop() + px(30);
        y += text(cr, x, y, b.title, 40, true, 0, bw, 2) + px(24);
        if (!b.description.empty()) {
            y += text(cr, x, y, b.description, TEXT_M, false, 0.1, bw, 9) + px(30);
        }
        std::vector<std::pair<std::string, std::string>> facts;
        if (!b.publisher.empty()) facts.push_back({tr("Publisher"), b.publisher});
        if (!b.series.empty()) facts.push_back({tr("Series"), b.series});
        if (!b.shelfmark.empty()) facts.push_back({tr("Classification"), b.shelfmark});
        if (!b.audience.empty()) facts.push_back({tr("Audience"), b.audience});
        if (!b.language.empty()) facts.push_back({tr("Language"), b.language});
        if (!b.extent.empty()) facts.push_back({tr("Extent"), b.extent});
        for (const auto& [k, v] : facts) {
            text(cr, x, y + px(24), k, TEXT_M, true, 0, bw * 0.4, 1);
            double vw = std::min(bw * 0.58, textWidth(cr, v, TEXT_M, false));
            text(cr, x + bw - vw, y + px(24), v, TEXT_M, false, 0.25, vw, 1);
            y += px(84);
            rule(cr, x, y - px(2), bw, 0.88);
        }
        y += px(20);
        auto link = [&](const std::string& label, std::function<void()> fn) {
            if (y + px(92) > contentBottom()) return;
            text(cr, x, y + px(24), label, 32, false, 0, bw - px(80), 1);
            icon(cr, Icon::Next, x + bw - px(48), y + px(22), px(44));
            hit(x, y, bw, px(92), fn);
            y += px(92);
            rule(cr, x, y - px(2), bw, 0.88);
        };
        if (!b.records.empty()) link(trf("Editions (%1)", {(long long)b.records.size()}), openEditions);
        for (const Related& r : rel) {
            Related copy = r;
            std::string label = r.type == "AUTHOR" ? trf("More by %1", {r.title})
                              : r.type == "SERIES" ? trf("Series: %1", {r.title}) : tr("Readers also borrowed");
            if (copy.type == "RECOMMENDATION") copy.title = tr("Readers also borrowed");
            link(label, [copy]() { openRelated(copy); });
        }
        pager(cr, pages);
        return;
    }

    // Page 1, like the Biblo app's title page: the cover big and centred, the
    // formats, where you stand, the actions, the facts, then the blurb.
    double y = contentTop() + px(30);
    // The cover takes what the rest leaves (up to 440), so nothing below it
    // ever runs into "More about this book".
    double need = px(28 + 94 + 68 + 12 + 176 + 80);  // gaps, chips, status, facts, the link
    {
        PangoLayout* l = layout(cr, b.title, 40, true, bw, 2, true);
        int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh); g_object_unref(l);
        need += lh + px(24 + 6 + 40);
        need += px(118);  // one row of buttons
        if (!b.loanId.empty()) need += px(36);
        need += px(170);  // a few lines of the blurb
    }
    double ch = std::clamp(contentBottom() - y - need, px(260), px(440)), cw = coverWidth(b, ch);
    cover(cr, b, (A.W - cw) / 2, y, cw, ch);
    y += ch + px(24);
    y += text(cr, x, y, b.title, 40, true, 0, bw, 2, true) + px(6);
    if (!b.author.empty()) y += text(cr, x, y, b.author, TEXT_M, false, 0.35, bw, 1, true);
    y += px(28);

    // Formats as chips; the e-book, what this app borrows, is the chosen one.
    bool hasEbook = std::find(b.formats.begin(), b.formats.end(), "ebook") != b.formats.end();
    {
        double cx = x;
        auto fchip = [&](const std::string& label, bool on) {
            double w = textWidth(cr, label, TEXT_S, on) + px(56), h = px(64);
            roundRect(cr, cx + px(1.5), y + px(1.5), w - px(3), h - px(3), px(32));
            double g = on ? 0 : 0.6;
            cairo_set_source_rgb(cr, g, g, g);
            cairo_set_line_width(cr, on ? px(3) : px(2));
            cairo_stroke(cr);
            text(cr, cx + px(28), y + px(14), label, TEXT_S, on, on ? 0 : 0.4);
            cx += w + px(16);
        };
        for (const auto& fm : b.formats) {
            if (fm == "ebook" || fm == "audiobook" || fm == "podcast") fchip(formatName(fm), fm == "ebook");
        }
        if (b.blue) fchip(tr("Always available"), false);
        if (cx > x) y += px(64 + 30);
    }

    if (!A.titleLoaded) {
        text(cr, x, y, tr("Loading…"), TEXT_M, false, 0.35);
        pager(cr, 1);
        return;
    }
    // Where you stand: the state on the left, the detail on the right.
    bool onLoan = !b.loanId.empty();
    bool reserved = !b.reservationId.empty();
    std::string state, sub, note;
    if (onLoan) {
        state = shared() && !b.ownerName.empty() ? trf("On loan to %1", {firstName(b.ownerName)}) : tr("On loan");
        sub = daysLeft(b.expires) <= 7 ? urgency(b.expires) : trf("Expires %1", {formatDate(b.expires)});
        note = tr("Read it in the Biblo app for now.");
    } else if (reserved) {
        bool ready = b.status == "ready";
        state = ready ? tr("Ready to borrow")
                      : (shared() && !b.ownerName.empty() ? trf("Reserved by %1", {firstName(b.ownerName)}) : tr("Reserved"));
        sub = ready ? (b.readyUntil > 0 ? trf("Borrow it by %1", {formatDate(b.readyUntil)}) : tr("It's your turn"))
            : b.queuePosition > 0 ? trf("%1 ahead of you", {(long long)b.queuePosition})
            : b.expectedDate > 0 ? trf("Expected around %1", {formatDate(b.expectedDate)}) : std::string();
    } else if (b.external) {
        state = tr("Not offered in your municipality");
    } else if (!hasEbook) {
        state = tr("Not available as an ebook");
    } else if (b.availability == "available") {
        state = tr("Available to borrow");
        sub = b.blue ? tr("Doesn't count toward your loans") : tr("Uses one of your e-book loans");
    } else if (b.availability == "reservable") {
        state = tr("All copies are out");
        sub = tr("Reserve to join the queue");
    } else {
        state = tr("Can't be borrowed right now");
    }
    {
        double sw = std::min(bw, textWidth(cr, state, 32, true));
        text(cr, x, y, state, 32, true, 0, sw, 1);
        double room = bw - sw - px(30);
        if (!sub.empty() && room > px(120)) {
            double dw = std::min(room, textWidth(cr, sub, TEXT_M, false));
            text(cr, x + bw - dw, y + px(2), sub, TEXT_M, false, 0.35, dw, 1);
        }
        y += px(54);
        if (!note.empty()) { text(cr, x, y - px(8), note, TEXT_XS, false, 0.4, bw, 1); y += px(36); }
        y += px(14);
    }

    // The actions, full width: the main one filled, then at most one more.
    struct Act { std::string label; std::function<void()> fn; bool enabled; };
    std::vector<Act> acts;
    Book copy = b;
    if (onLoan) {
        if (b.renewable) acts.push_back({A.busy ? tr("Renewing…") : tr("Renew"), [copy]() { doRenew({copy}); }, !A.busy});
        // Biblo has no early return for digital loans; only the demo patrons can.
        if (A.core->mocked())
            acts.push_back({A.busy && !b.renewable ? tr("Returning…") : tr("Return"), [copy]() { doReturn(copy); }, !A.busy});
    } else if (reserved && b.status == "ready") {
        acts.push_back({A.busy ? tr("Borrowing…") : tr("Borrow"), [copy]() { doConvert(copy); }, !A.busy});
    } else if (!reserved && hasEbook && !b.external) {
        if (b.availability == "reservable") acts.push_back({A.busy ? tr("Reserving…") : tr("Reserve"), doReserve, !A.busy});
        else if (b.availability == "available") acts.push_back({A.busy ? tr("Borrowing…") : tr("Borrow"), doBorrow, !A.busy});
    }
    std::string st = sampleState.count(b.id) ? sampleState[b.id] : sampleOnKindle(b) ? "done" : "";
    if (hasEbook)
        acts.push_back({st == "downloading" ? tr("Downloading…") : st == "done" ? tr("Sample on your Kindle ✓") : tr("Read a sample"),
                        [copy]() { getSample(copy); }, !sampleState.count(b.id)});
    // One row: the main action filled, the second beside it (side by side
    // leaves room for the blurb on this page).
    size_t n = std::min<size_t>(2, acts.size());
    double bwid = n == 2 ? (bw - px(20)) / 2 : bw;
    for (size_t i = 0; i < n; ++i) {
        // The sample is never the main action, even when it is the only one.
        bool sample = hasEbook && i + 1 == acts.size();
        button(cr, x + i * (bwid + px(20)), y, bwid, px(100), acts[i].label, i == 0 && !sample, acts[i].fn, acts[i].enabled);
    }
    if (n) y += px(100 + 18);
    y += px(12);

    // Facts with icons, in equal columns between hairlines.
    std::string length;
    for (const auto& r : b.records)
        if (r.value("format", "") == "ebook" && !r.value("extent", "").empty()) { length = r.value("extent", ""); break; }
    if (length.empty()) length = b.extent;
    std::vector<std::pair<Icon, std::string>> facts;
    if (!b.year.empty()) facts.push_back({Icon::Calendar, b.year});
    if (!b.language.empty()) facts.push_back({Icon::Globe, b.language});
    if (!length.empty()) facts.push_back({Icon::Clock, length});
    if (!b.audience.empty()) facts.push_back({Icon::People, b.audience});
    if (!facts.empty()) {
        rule(cr, 0, y, A.W, 0.85);
        double colW = bw / facts.size();
        for (size_t i = 0; i < facts.size(); ++i) {
            double cx = x + i * colW;
            icon(cr, facts[i].first, cx + (colW - px(44)) / 2, y + px(22), px(44));
            text(cr, cx + px(6), y + px(76), facts[i].second, TEXT_XS, false, 0.2, colW - px(12), 2, true);
        }
        y += px(150);
        rule(cr, 0, y, A.W, 0.85);
        y += px(26);
    }

    // The blurb in what is left, and the way to the rest.
    auto more = [&]() {
        double ly = contentBottom() - px(70);
        text(cr, x, ly + px(14), tr("More about this book"), TEXT_M, true, 0, bw - px(60), 1);
        icon(cr, Icon::Next, x + bw - px(44), ly + px(12), px(40));
        hit(0, ly, A.W, px(70), []() { A.page = 1; redraw(); });
        return ly;
    };
    double limit = more();
    if (!b.description.empty() && limit - y > px(80)) {
        text(cr, x, y, tr("About this book"), TEXT_M, true);
        y += px(48);
        int lines = std::max(1, (int)((limit - y - px(10)) / px(38)));
        text(cr, x, y, b.description, TEXT_S, false, 0.1, bw, lines);
    }
    const std::string& notice = A.status.empty() ? A.titleSlot.err : A.status;
    if (!notice.empty()) {
        double sy = contentBottom() - px(60);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_rectangle(cr, 0, sy - px(10), A.W, px(70));
        cairo_fill(cr);
        text(cr, x, sy, notice, TEXT_S, true, 0, bw, 1);
    }
    pager(cr, pages);
}

// "Borrow on whose card?", as a sheet: one row per person, then Cancel.
void drawChooser(cairo_t* cr) {
    double w = A.W - 2 * px(MARGIN), x = px(MARGIN);
    double rowH = px(120);
    double h = px(56 + 130) + A.chooser.options.size() * rowH + px(150);
    double y = sheet(cr, h, []() { A.chooser.open = false; });
    std::string q = A.chooser.reserve ? trf("Reserve “%1” on whose card?", {A.title.title})
                                      : trf("Borrow “%1” on whose card?", {A.title.title});
    text(cr, x, y, q, 36, true, 0, w, 2, true);
    y += px(130);
    for (const auto& c : A.chooser.options) {
        rule(cr, x, y, w, 0.8);
        text(cr, x, y + px(22), c.person.name, 36, true, 0, w, 1);
        text(cr, x, y + px(70), c.detail, TEXT_S, false, 0.35, w, 1);
        std::string id = c.person.id;
        bool reserve = A.chooser.reserve;
        hit(x, y, w, rowH, [id, reserve]() { A.chooser.open = false; reserve ? reserveAs(id) : borrowAs(id); });
        y += rowH;
    }
    rule(cr, x, y, w, 0.8);
    button(cr, x, y + px(30), w, px(100), tr("Cancel"), false, []() { A.chooser.open = false; redraw(); });
}

// A title's editions, with what the catalogue knows about each.
void drawEditions(cairo_t* cr) {
    header(cr, trf("Editions (%1)", {(long long)A.title.records.size()}), true);
    const auto& recs = A.title.records;
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(10), rowH = px(250);
    PageSpan span = paginate((int)recs.size(), (int)((contentBottom() - y) / rowH));
    for (int i = span.from; i < span.to; ++i) {
        const auto& r = recs[i];
        auto get = [&](const char* k) { return r.contains(k) && r[k].is_string() ? r[k].get<std::string>() : std::string(); };
        std::string line1 = formatName(get("format"));
        if (!get("year").empty()) line1 += " · " + get("year");
        if (!get("publisher").empty()) line1 += " · " + get("publisher");
        std::string line2;
        auto add = [&](const std::string& t) { if (!t.empty()) line2 += (line2.empty() ? "" : " · ") + t; };
        if (r.contains("pages") && r["pages"].is_number()) add(trf("%1 pages", {(long long)r["pages"].get<int>()}));
        add(get("extent"));
        add(get("language"));
        if (!get("edition").empty()) add(trf("Edition %1", {get("edition")}));
        if (!get("isbn").empty()) add(trf("ISBN %1", {get("isbn")}));
        std::string people;
        if (r.contains("contributors"))
            for (const auto& c : r["contributors"]) if (c.is_string()) people += (people.empty() ? "" : ", ") + c.get<std::string>();
        double ty = y + px(24);
        ty += text(cr, x, ty, line1, TEXT_L, true, 0, w, 1) + px(8);
        ty += text(cr, x, ty, get("title"), TEXT_M, false, 0.15, w, 1) + px(8);
        if (!line2.empty()) ty += text(cr, x, ty, line2, TEXT_S, false, 0.35, w, 2) + px(6);
        if (!people.empty()) text(cr, x, ty, people, TEXT_S, false, 0.35, w, 1);
        y += rowH;
        rule(cr, x, y - px(2), w, 0.85);
    }
    pager(cr, span.pages);
}
