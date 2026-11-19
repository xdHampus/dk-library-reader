// My Loans: loans with the quota, renewing; reservations, ready and queued.
#include <algorithm>
#include <map>

#include "app.h"
#include "draw.h"
#include "i18n.h"
#include "rows.h"
#include "screens.h"
#include "text.h"

// "Expires in 3 days", Biblo's urgency wording, else the date.
std::string urgency(int64_t due) {
    int d = daysLeft(due);
    if (d < 0) return tr("Expired");
    if (d == 0) return tr("Expires today");
    if (d == 1) return tr("Expires tomorrow");
    if (d <= 7) return trf("Expires in %1 days", {(long long)d});
    return trf("Expires %1", {formatDate(due)});
}

void showHowLoansWork() {
    const AccountInfo& a = A.account;
    int days = a.loanDays > 0 ? a.loanDays : 30;
    std::string body = trf(
        "You can borrow up to %1 e-books and %2 audiobooks at a time.\n\n"
        "A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.\n\n"
        "Some titles are always available (\"Bøger, du altid kan låne\"). They don't count toward your loans, but you can have at most %4 of them at once.\n\n"
        "If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.",
        {(long long)a.ebookLoansMax, (long long)a.audioLoansMax, (long long)days, (long long)a.blueMax});
    showPanel(tr("How loans work"), body, {{tr("OK"), nullptr}});
}

// E-books, audiobooks and always-available titles: borrowed and what's left.
static double quotaStrip(cairo_t* cr, double y, double width) {
    const AccountInfo& a = A.account;
    struct Col { const char* label; int used, max; };
    Col cols[] = {{N_("E-BOOKS"), a.ebookLoansUsed, a.ebookLoansMax},
                  {N_("AUDIOBOOKS"), a.audioLoansUsed, a.audioLoansMax},
                  {N_("ALWAYS AVAILABLE"), a.blueUsed, a.blueMax}};
    double w = width / 3.0;
    for (int i = 0; i < 3; ++i) {
        double x = px(MARGIN) + i * w;
        text(cr, x, y, tr(cols[i].label), 24, true, 0.4, w - px(20), 1);
        text(cr, x, y + px(36), trf("%1 borrowed", {(long long)cols[i].used}), 32, true, 0, w - px(20), 1);
        int left = std::max(0, cols[i].max - cols[i].used);
        text(cr, x, y + px(80), trf("%1 left of %2", {(long long)left, (long long)cols[i].max}), TEXT_XS, false, 0.4, w - px(20), 1);
    }
    return px(126);
}

void drawLoans(cairo_t* cr) {
    header(cr, tr("My Loans"), false);
    if (!A.loansLoaded) { centerMessage(cr, A.loansSlot.loading ? tr("Loading…") : A.loansSlot.err); return; }
    // Library-style filter tabs, and "How loans work" on the right.
    double y = contentTop() + px(24);
    if (A.offlineLoanAvailable) {
        button(cr, px(MARGIN), y, A.W - 2 * px(MARGIN), px(76), tr("Offline book"), false, openOfflineLoan, !A.busy);
        y += px(94);
    }
    std::string t1 = trf("Loans (%1)", {(long long)A.loans.size()});
    std::string t2 = trf("Reservations (%1)", {(long long)A.reservations.size()});
    double w1 = textWidth(cr, t1, 32, !A.showReservations);
    text(cr, px(MARGIN), y, t1, 32, !A.showReservations, A.showReservations ? 0.35 : 0);
    double x2 = px(MARGIN) + w1 + px(60);
    double w2 = textWidth(cr, t2, 32, A.showReservations);
    text(cr, x2, y, t2, 32, A.showReservations, A.showReservations ? 0 : 0.35);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_rectangle(cr, A.showReservations ? x2 : px(MARGIN), y + px(52), A.showReservations ? w2 : w1, px(5));
    cairo_fill(cr);
    hit(px(MARGIN) - px(20), y - px(20), w1 + px(40), px(90), []() { A.showReservations = false; A.page = 0; redraw(); });
    hit(x2 - px(20), y - px(20), w2 + px(40), px(90), []() { A.showReservations = true; A.page = 0; redraw(); });
    std::string how = tr("How loans work");
    double hw = std::min(textWidth(cr, how, TEXT_S, false), A.W - px(MARGIN) - (x2 + w2 + px(40)));
    if (hw < px(60)) hw = 0;  // no room beside the tabs: the Account page has it too
    if (hw > 0) {
        text(cr, A.W - px(MARGIN) - hw, y + px(4), how, TEXT_S, false, 0.35, hw, 1);
        hit(A.W - px(MARGIN) - hw - px(20), y - px(20), hw + px(40), px(90), showHowLoansWork);
    }
    y += px(80);
    rule(cr, 0, y, A.W, 0.85);
    y += px(10);

    if (!A.showReservations) {
        if (A.account.feesOutstanding > 0) {
            drawBanner(cr, y - px(6), trf("Unpaid fees: %1", {kroner(A.account.feesOutstanding)}), tr("Pay at your library or in the Biblo app."));
            y += px(140);
        }
        y += px(14);
        // The quota strip, with Renew all beside it when any loan can be renewed.
        std::vector<Book> renewable;
        for (const auto& b : A.loans) if (b.renewable) renewable.push_back(b);
        double stripW = A.W - 2 * px(MARGIN) - (renewable.empty() ? 0 : px(250));
        if (!renewable.empty())
            button(cr, A.W - px(MARGIN) - px(230), y + px(22), px(230), px(80), A.busy ? tr("Renewing…") : tr("Renew all"), false,
                   [renewable]() { doRenew(renewable); }, !A.busy);
        y += quotaStrip(cr, y, stripW);
        rule(cr, 0, y, A.W, 0.85);
        if (A.loans.empty()) { centerMessage(cr, tr("No loans right now.\nBorrow a book from Home or Search.")); return; }
        PageSpan span = paginate((int)A.loans.size(), rowsPerPage(y));
        for (int i = span.from; i < span.to; ++i) {
            const Book& b = A.loans[i];
            std::string detail = urgency(b.expires);
            if (shared() && !b.ownerName.empty()) detail = firstName(b.ownerName) + " · " + detail;
            if (b.blue) detail += "\n" + tr("Always available");
            if (!A.core->mocked() && b.loanFormat == "ebook")
                y += bookRow(cr, b, y, detail, tr("Read"), [b]() { getLoan(b); });
            else if (b.renewable) y += bookRow(cr, b, y, detail, tr("Renew"), [b]() { doRenew({b}); });
            // Biblo has no early return for digital loans; only the demo patrons can.
            else if (A.core->mocked()) y += bookRow(cr, b, y, detail, tr("Return"), [b]() { doReturn(b); });
            else y += bookRow(cr, b, y, detail, "", nullptr);
        }
        pager(cr, span.pages);
        return;
    }

    // Reservations: ready to borrow first, then the queue, each with a header.
    std::vector<Book> ready, waiting;
    for (const auto& b : A.reservations) (b.status == "ready" ? ready : waiting).push_back(b);
    if (ready.empty() && waiting.empty()) { centerMessage(cr, tr("No reservations.\nReserve a book that's out, and borrow it when it's your turn.")); return; }
    struct Item { bool header; std::string label; Book book; bool isReady; };
    std::vector<Item> items;
    if (!ready.empty()) {
        items.push_back({true, trf("READY TO BORROW (%1)", {(long long)ready.size()}), {}, true});
        for (const auto& b : ready) items.push_back({false, "", b, true});
    }
    if (!waiting.empty()) {
        items.push_back({true, trf("IN QUEUE (%1)", {(long long)waiting.size()}), {}, false});
        for (const auto& b : waiting) items.push_back({false, "", b, false});
    }
    double headerH = px(70), rowH = px(ROW_BOOK + 2);
    std::vector<double> heights, need;
    for (const auto& it : items) {
        heights.push_back(it.header ? headerH : rowH);
        need.push_back(it.header ? headerH + rowH : rowH);  // keep a header with its first row
    }
    PageSpan span = paginate(heights, need, y, contentBottom());
    for (int i = span.from; i < span.to; ++i) {
        const Item& it = items[i];
        if (it.header) {
            text(cr, px(MARGIN), y + px(24), it.label, TEXT_XS, true, 0.4);
            y += headerH;
            continue;
        }
        const Book& b = it.book;
        std::string who = shared() && !b.ownerName.empty() ? firstName(b.ownerName) + " · " : "";
        if (it.isReady) {
            std::string detail = who + (b.readyUntil > 0 ? trf("Borrow by %1", {formatDate(b.readyUntil)}) : tr("Ready to borrow"));
            y += bookRow(cr, b, y, detail, tr("Borrow"), [b]() { doConvert(b); });
        } else {
            std::string detail = who;
            if (b.queuePosition > 0) detail += trf("%1 ahead of you in the queue", {(long long)b.queuePosition});
            else if (b.expectedDate > 0) detail += trf("Expected around %1", {formatDate(b.expectedDate)});
            else detail += tr("In the queue");
            y += bookRow(cr, b, y, detail, "", nullptr);
        }
    }
    pager(cr, span.pages);
}

void doReturn(const Book& b) {
    A.busy = true;
    std::string loanId = b.loanId, owner = b.ownerId;
    redraw();
    async<bool>([loanId, owner](std::string& e) { return A.core->returnLoan(loanId, owner, e); },
                [](bool, std::string err) {
                    A.busy = false;
                    A.loansLoaded = false;
                    A.accountLoaded = false;
                    if (!err.empty()) { A.status = err; redraw(); return; }
                    if (A.screen == Screen::Title) afterAccountChange("", tr("Returned."));
                    else go(A.screen);
                });
}

void doRenew(std::vector<Book> loans) {
    if (loans.empty()) return;
    A.busy = true;
    redraw();
    // Renew per owner: on a shared Kindle the loans can be on different cards.
    // The loan period comes from the account, for the message.
    async<int>([loans](std::string& err) {
        std::map<std::string, biblo::json> byOwner;
        for (const auto& b : loans) byOwner[b.ownerId].push_back(b.loanId);
        for (auto& [owner, ids] : byOwner) {
            biblo::json args{{"loanIds", ids}};
            if (!owner.empty()) args["account"] = owner;
            A.core->call("renew", args, err);
        }
        std::string ae;
        AccountInfo a = A.core->account(ae, loans.front().ownerId);
        return ae.empty() && a.loanDays > 0 ? a.loanDays : 30;
    }, [n = loans.size()](int days, std::string err) {
        A.busy = false;
        A.loansLoaded = false;
        std::string ok = n == 1 ? trf("Renewed. The loan runs %1 more days.", {(long long)days})
                                : trf("Renewed %1 loans.", {(long long)n});
        if (A.screen == Screen::Title) { afterAccountChange(err, ok); return; }
        go(A.screen);
        A.status = err.empty() ? ok : err;
        redraw();
    });
}

void doConvert(const Book& b) {
    A.busy = true;
    redraw();
    std::string rid = b.reservationId, owner = b.ownerId;
    async<bool>([rid, owner](std::string& e) {
        biblo::json args{{"reservationId", rid}};
        if (!owner.empty()) args["account"] = owner;
        return !A.core->call("convert_reservation", args, e).is_null();
    }, [](bool, std::string err) {
        A.busy = false;
        A.loansLoaded = false;
        A.accountLoaded = false;
        if (A.screen == Screen::Loans) { A.showReservations = err.empty() ? false : A.showReservations; go(Screen::Loans); }
        A.status = err.empty() ? tr("Borrowed. It's on My Loans.") : err;
        redraw();
    });
}

struct LoansData {
    std::vector<Book> loans, reservations;
    AccountInfo account;
    bool haveAccount = false;
    bool offlineLoanAvailable = false;
    Session session;  // whose loans these are, for the owner labels
};

void loadLoans() {
    unsigned g = A.loansSlot.start();
    async<LoansData>(
        [](std::string& err) {
            LoansData d;
            d.loans = A.core->loans(err);
            d.reservations = A.core->reservations(err);
            std::string ae;
            d.account = A.core->account(ae);  // for the quota strip and the fees banner
            d.haveAccount = ae.empty();
            d.session = readSession();
            std::string offlineError;
            const auto offline = A.core->call("offline_loan_available", {}, offlineError);
            d.offlineLoanAvailable = offline.is_object() && offline.value("available", false);
            return d;
        },
        [g](LoansData d, std::string err) {
            if (!A.loansSlot.finish(g, err)) return;
            applySession(d.session);
            A.offlineLoanAvailable = d.offlineLoanAvailable;
            A.loans = std::move(d.loans);
            A.reservations = std::move(d.reservations);
            if (d.haveAccount) { A.account = d.account; A.accountLoaded = true; }
            A.loansLoaded = err.empty();
            redraw();
        });
}
