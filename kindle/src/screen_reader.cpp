// Protected-loan actions shared by My Loans and the title screen.
#include "app.h"
#include "i18n.h"
#include "reader_view.h"
#include "screens.h"

static void showProtectedLoan(const std::string& title, const biblo::json& book) {
    const biblo::json labels{
        {"lang", i18n::danish() ? "da" : "en"}, {"back", tr("Back")},
        {"contents", tr("Contents")}, {"settings", tr("Reading settings")},
        {"previous", tr("Previous page")}, {"next", tr("Next page")}, {"dismiss", tr("Close")},
        {"font", tr("Text size")}, {"smaller", tr("Smaller text")}, {"larger", tr("Larger text")},
        {"page", tr("Page %1 of %2")}, {"loading", tr("Opening the e-book…")},
        {"save", tr("Save offline")}, {"saving", tr("Saving…")}, {"saved", tr("Saved for offline reading")},
        {"saveError", tr("Could not save the offline book.")}, {"error", tr("Could not open the e-book.")}
    };
    const auto result = runReaderView(GTK_WINDOW(A.window), *A.core, title, book, labels);
    if (result == ReaderExit::Expired) A.status = tr("This reading session has ended");
    else if (result == ReaderExit::Failed) A.status = tr("Could not open the e-book.");
    async<biblo::json>(
        [reader = book.value("reader", "")](std::string& err) {
            return A.core->call("close_loan_reader", {{"reader", reader}}, err);
        },
        [](biblo::json, std::string) {
            if (A.screen == Screen::Loans) loadLoans();
        });
}

static void readSavedLoan(bool recheck) {
    if (A.busy) return;
    A.busy = true;
    A.status.clear();
    redraw();
    struct Opened { biblo::json book; std::string code; };
    async<Opened>([recheck](std::string& err) {
        Opened opened;
        opened.book = A.core->call("open_offline_loan", {{"recheck", recheck}}, err, &opened.code);
        return opened;
    }, [recheck](Opened opened, std::string err) {
        A.status = std::move(err);
        if (opened.book.is_null() && recheck && A.screen == Screen::Loans) loadLoans();
        bool check = false;
        if (!opened.book.is_null()) showProtectedLoan(opened.book.value("title", ""), opened.book);
        else if (!A.status.empty()) {
            const bool offerCheck = !recheck && opened.code == "reader_recheck";
            auto* notice = gtk_message_dialog_new(GTK_WINDOW(A.window), GTK_DIALOG_MODAL,
                GTK_MESSAGE_INFO, offerCheck ? GTK_BUTTONS_NONE : GTK_BUTTONS_OK, "%s", A.status.c_str());
            if (offerCheck) {
                gtk_dialog_add_button(GTK_DIALOG(notice), tr("Cancel").c_str(), GTK_RESPONSE_CANCEL);
                gtk_dialog_add_button(GTK_DIALOG(notice), tr("Check with Biblo").c_str(), GTK_RESPONSE_APPLY);
            }
            check = gtk_dialog_run(GTK_DIALOG(notice)) == GTK_RESPONSE_APPLY;
            gtk_widget_destroy(notice);
        }
        A.busy = false;
        redraw();
        if (check) readSavedLoan(true);
    });
}

void openOfflineLoan() { readSavedLoan(false); }

void getLoan(const Book& book) {
    if (A.busy) return;
    A.busy = true;
    A.status = tr("Downloading the e-book…");
    redraw();
    async<biblo::json>([loanId = book.loanId, owner = book.ownerId](std::string& err) {
        return A.core->call("read_loan", {{"loanId", loanId}, {"account", owner}}, err);
    }, [title = book.title](biblo::json opened, std::string err) {
        A.status = std::move(err);
        if (!opened.is_null()) showProtectedLoan(title, opened);
        else if (A.screen == Screen::Loans && !A.status.empty())
            showPanel(tr("Could not open the e-book."), A.status, {{tr("OK"), nullptr}});
        A.busy = false;
        redraw();
    });
}
