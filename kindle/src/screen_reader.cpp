// Protected-loan actions shared by My Loans and the title screen.
#include <ctime>

#include "app.h"
#include "draw.h"
#include "i18n.h"
#include "reader_view.h"
#include "screens.h"
#include "text.h"

namespace {

biblo::json loanArgs(const Book& b) {
    return {{"loanId", b.loanId}, {"account", b.ownerId}};
}

std::string loanKey(const Book& b) {
    return downloadKey("loan", b.ownerId + ":" + b.loanId);
}

bool sameLoan(const Book& a, const Book& b) {
    return a.loanId == b.loanId && a.ownerId == b.ownerId;
}

void setSaved(const Book& b, bool saved) {
    if (sameLoan(A.title, b)) A.title.loanSaved = saved;
    for (auto& loan : A.loans)
        if (sameLoan(loan, b)) loan.loanSaved = saved;
}

void loanError(const std::string& err) {
    A.status = err;
    if (!err.empty() && A.screen == Screen::Loans)
        showPanel(tr("Could not open the e-book."), err, {{tr("OK"), nullptr}});
}

void showProtectedLoan(const std::string& title, const biblo::json& book) {
    const biblo::json labels{
        {"lang", i18n::danish() ? "da" : "en"}, {"back", tr("Back")},
        {"contents", tr("Contents")}, {"settings", tr("Reading settings")},
        {"previous", tr("Previous page")}, {"next", tr("Next page")}, {"dismiss", tr("Close")},
        {"font", tr("Font")}, {"textSize", tr("Text size")},
        {"smaller", tr("Smaller text")}, {"larger", tr("Larger text")},
        {"margins", tr("Margins")}, {"lineSpacing", tr("Line spacing")},
        {"alignment", tr("Text alignment")}, {"apply", tr("Apply")},
        {"publisher", tr("Publisher default")}, {"serif", tr("Serif")}, {"sans", tr("Sans serif")},
        {"narrow", tr("Narrow")}, {"normal", tr("Normal")}, {"wide", tr("Wide")},
        {"compact", tr("Compact")}, {"relaxed", tr("Relaxed")},
        {"start", tr("Align to start")}, {"justify", tr("Justified")},
        {"settingsError", tr("Could not save reading settings.")},
        {"page", tr("Page %1 of %2")}, {"loading", tr("Opening the e-book…")},
        {"error", tr("Could not open the e-book.")}
    };
    const auto result = runReaderView(GTK_WINDOW(A.window), *A.core, title, book, labels);
    if (result == ReaderExit::Expired) loanError(tr("This reading session has ended"));
    else if (result == ReaderExit::Failed) loanError(tr("Could not open the e-book."));
    async<biblo::json>(
        [reader = book.value("reader", "")](std::string& err) {
            return A.core->call("close_loan_reader", {{"reader", reader}}, err);
        }, [](biblo::json, std::string) {});
}

void readLoan(const Book& b, bool recheck = false) {
    if (A.busy) return;
    A.busy = true;
    A.status.clear();
    redraw();
    struct Opened { biblo::json book; std::string code; };
    auto args = loanArgs(b);
    args["recheck"] = recheck;
    async<Opened>([args](std::string& err) {
        Opened opened;
        opened.book = A.core->call("open_offline_loan", args, err, &opened.code);
        return opened;
    }, [b, recheck](Opened opened, std::string err) {
        bool check = false;
        if (!opened.book.is_null()) {
            showProtectedLoan(opened.book.value("title", b.title), opened.book);
        } else if (!recheck && opened.code == "reader_recheck") {
            auto* notice = gtk_message_dialog_new(GTK_WINDOW(A.window), GTK_DIALOG_MODAL,
                GTK_MESSAGE_INFO, GTK_BUTTONS_NONE, "%s", err.c_str());
            gtk_dialog_add_button(GTK_DIALOG(notice), tr("Cancel").c_str(), GTK_RESPONSE_CANCEL);
            gtk_dialog_add_button(GTK_DIALOG(notice), tr("Check with Biblo").c_str(), GTK_RESPONSE_APPLY);
            check = gtk_dialog_run(GTK_DIALOG(notice)) == GTK_RESPONSE_APPLY;
            gtk_widget_destroy(notice);
        } else {
            if (opened.code == "not_found") {
                setSaved(b, false);
                if (A.screen == Screen::Loans) loadLoans();
                else if (A.screen == Screen::Title && sameLoan(A.title, b)) enterTitle();
            }
            loanError(err);
        }
        A.busy = false;
        redraw();
        if (check) readLoan(b, true);
    });
}

void downloadLoan(const Book& b) {
    const auto key = loanKey(b);
    auto& state = A.downloads[key];
    if (state.phase == DownloadState::Downloading) {
        state.cancel->store(true);
        return;
    }
    state = DownloadState();
    state.phase = DownloadState::Downloading;
    state.gen = ++A.downloadGen;
    state.cancel = std::make_shared<std::atomic<bool>>(false);
    const auto gen = state.gen;
    const auto cancel = state.cancel;
    A.status.clear();
    redraw();
    async<std::string>([key, gen, cancel, args = loanArgs(b)](std::string& err) {
        ProgressThrottle throttle;
        auto progress = [&](int64_t done, int64_t total) {
            if (throttle.due(done, total, g_get_monotonic_time() / 1000)) {
                const double fraction = progressFraction(done, total);
                bg::onMain([key, gen, fraction]() {
                    auto it = A.downloads.find(key);
                    if (it == A.downloads.end() || it->second.gen != gen) return;
                    it->second.fraction = fraction;
                    if (A.screen == Screen::Title || A.screen == Screen::Loans) redraw();
                });
            }
            return !cancel->load();
        };
        std::string code;
        A.core->call("download_loan", args, err, &code, progress);
        return code;
    }, [b, key, gen](std::string code, std::string err) {
        auto it = A.downloads.find(key);
        if (it == A.downloads.end() || it->second.gen != gen) return;
        A.downloads.erase(it);
        if (err.empty()) setSaved(b, true);
        else if (code != "cancelled" &&
                 (A.screen == Screen::Loans || (A.screen == Screen::Title && sameLoan(A.title, b)))) loanError(err);
        redraw();
    });
}

void removeLoan(const Book& b) {
    showPanel(trf("Remove “%1”?", {b.title}),
        tr("The file is deleted from this Kindle. You can download it again at any time."),
        {{tr("Remove"), [b]() {
            async<biblo::json>([args = loanArgs(b)](std::string& err) {
                return A.core->call("delete_offline_loan", args, err);
            }, [b](biblo::json removed, std::string err) {
                if (removed.is_null()) loanError(err);
                else {
                    setSaved(b, false);
                    if (b.offlineLoan && A.screen == Screen::Loans) loadLoans();
                }
                redraw();
            });
        }}, {tr("Cancel"), nullptr}});
}

}  // namespace

bool hasLoanAction(const Book& b) {
    return !A.core->mocked() && b.loanFormat == "ebook" && !b.loanId.empty() &&
        (b.loanSaved || (!b.offlineLoan && b.expires > std::time(nullptr)));
}

void drawLoanAction(cairo_t* cr, const Book& b, double x, double y, double w, double h, bool primary) {
    const auto it = A.downloads.find(loanKey(b));
    if (it != A.downloads.end() && it->second.phase == DownloadState::Downloading) {
        const double fraction = it->second.fraction;
        const auto percent = percentText(fraction);
        progressButton(cr, x, y, w, h, percent.empty() ? tr("Downloading…") : percent, fraction,
            [b]() { downloadLoan(b); });
    } else if (b.loanSaved) {
        button(cr, x, y, w - h - px(16), h, tr("Read"), primary, [b]() { readLoan(b); }, !A.busy);
        if (!A.busy) iconButton(cr, x + w - h, y, h, Icon::Trash, [b]() { removeLoan(b); });
    } else {
        button(cr, x, y, w, h, tr("Download"), primary, [b]() { downloadLoan(b); }, !A.busy);
    }
}
