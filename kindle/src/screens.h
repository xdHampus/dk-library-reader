// The screens: what each draws, what go() starts when it is shown, and the
// actions other screens and the preview driver reach for.
#pragma once
#include <cairo.h>
#include <gtk/gtk.h>

#include <string>
#include <vector>

#include "core.h"
#include "downloads.h"

// Home, categories, shelves (screen_home.cpp).
void drawHome(cairo_t* cr);
void drawCategory(cairo_t* cr);
void drawShelf(cairo_t* cr);
void loadHomeSection();
void enterCategory();
void openShelf(const Shelf& sh);
void openRelated(const Related& r);
void openCategory(const std::string& id, const std::string& title);

// Search and filters (screen_search.cpp).
void drawSearch(cairo_t* cr);
void drawFilters(cairo_t* cr);
void enterSearch();
void enterFilters();
void runSearch(const std::string& q, const std::string& type = "");
void onSearchTyped(GtkEditable*, gpointer);
void loadPrefs();
void savePrefs();

// My Loans and reservations (screen_loans.cpp).
void drawLoans(cairo_t* cr);
void loadLoans();
bool hasLoanAction(const Book& b);
void drawLoanAction(cairo_t* cr, const Book& b, double x, double y, double w, double h, bool primary);
// "Expires in 3 days", Biblo's urgency wording, else the date.
std::string urgency(int64_t due);
void showHowLoansWork();
void doRenew(std::vector<Book> loans);
void doConvert(const Book& b);

// A title, its editions and the whose-card chooser (screen_title.cpp).
void drawTitle(cairo_t* cr);
void drawEditions(cairo_t* cr);
void drawChooser(cairo_t* cr);
// "More about this book": the whole blurb, details, editions, related lists.
void drawTitleMore(cairo_t* cr);
void openTitleMore();
void enterTitle();
void openTitle(const Book& b);
void openEditions();
// The related lists the title page offers: author, series, recommendations.
std::vector<Related> shownRelated(const Book& b);
void doBorrow();
void showOnline(const Book& b);  // an eReolen Global title: Libby and its QR code
void doReserve();
void doFavorite();

// Samples and other downloads (screen_downloads.cpp).
// Starts the title's sample download, or cancels it while it runs.
void getSample(const Book& b);
// Re-reads a work's download state from disk (after the title loads).
void refreshDownload(const std::string& kind, const std::string& workId);
// Asks, then deletes the file and the app's copies of it.
void confirmRemove(const Download& d);
void drawDownloads(cairo_t* cr);
void enterDownloads();
// Preview only: shows a download stopped at `fraction` (-1: size unknown).
void freezeDownload(const std::string& kind, const std::string& workId, double fraction);
// After a borrow, return, renew or reserve: the error, or reload the title and show `ok`.
void afterAccountChange(const std::string& err, const std::string& ok);

// Account, messages, settings, contact, PIN, help (screen_account.cpp).
void drawAccount(cairo_t* cr);
void drawMessages(cairo_t* cr);
void drawMessage(cairo_t* cr);
void drawSettings(cairo_t* cr);
void drawEditContact(cairo_t* cr);
void drawChangePin(cairo_t* cr);
void drawHelp(cairo_t* cr);
void loadAccount();
void enterMessages();
void enterMessage();
void enterHelp();
void editContact(const std::string& kind);
void saveContact();
void savePin();
void confirmChangeLibrary();

// Sign-in and the library list (screen_login.cpp).
void drawLogin(cairo_t* cr);
void drawLibraries(cairo_t* cr);
void enterLibraries();
void onLibraryTyped(GtkEditable*, gpointer);
void doLogin();

// Screenshot driver (preview.cpp): parses --shot/--steps; true if it will run.
bool previewArgs(int argc, char** argv, int& i);
bool previewWanted();
void startPreview();
