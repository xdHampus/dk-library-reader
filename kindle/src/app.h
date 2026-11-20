// The app's shared state and navigation. One App, `A`, lives for the whole
// run; screens draw from it on the GTK main thread and workers report into it
// through async() callbacks (see async.h). State that only one screen uses
// lives in that screen's file.
#pragma once
#include <gtk/gtk.h>

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "async.h"
#include "core.h"
#include "covers.h"
#include "downloads.h"

enum class Screen { Login, Libraries, Home, Shelf, Search, Loans, Title, Account,
                    Messages, Message, Editions, Filters, Settings, EditContact, ChangePin, Help, Category,
                    TitleMore, Downloads };

struct App {
    Core* core = nullptr;
    GtkWidget* window = nullptr;
    GtkWidget* fixed = nullptr;
    GtkWidget* area = nullptr;
    // Real entries laid over the drawing where text is typed.
    GtkWidget* searchEntry = nullptr;
    GtkWidget* cardEntry = nullptr;
    GtkWidget* pinEntry = nullptr;
    GtkWidget* editEntry = nullptr;
    GtkWidget* pinOldEntry = nullptr;
    GtkWidget* pinNewEntry = nullptr;
    GtkWidget* pinNew2Entry = nullptr;
    GtkWidget* libraryEntry = nullptr;
    int W = 1236, H = 1648;
    double s = 1.0;  // scale against the 1236 px Paperwhite 5 layout

    Screen screen = Screen::Home;
    std::vector<Screen> back;   // where the back arrow returns to
    int page = 0;
    std::string status;         // one-line notice on the current screen; go() clears it

    // The session as last read by a worker: drawing and tap handlers use
    // these instead of asking Core, which may be blocked on the network.
    bool signedIn = false;
    std::string agency;         // library id, "" until one is chosen
    std::vector<Person> people; // everyone signed in on this device
    std::string libraryName;    // of `agency`, for the sign-in screen

    // What each screen loads; see Slot in async.h.
    Slot homeSlot[3], categorySlot, shelfSlot, searchSlot, titleSlot, loansSlot, accountSlot, messagesSlot,
         chooserSlot;
    bool busy = false;          // a borrow / return / reserve / settings change in flight
    bool signingIn = false;
    bool addingPerson = false;  // the sign-in screen adds a second person

    // Home tabs: "discover" (the front page), "always", "categories".
    std::string homeSection = "discover";
    std::vector<Shelf> shelves, alwaysShelves;
    std::vector<std::pair<std::string, std::string>> categories;  // id, title
    bool homeLoaded[3] = {false, false, false};
    std::string categoryId, categoryTitle;
    std::vector<Shelf> categoryShelves;
    bool categoryLoaded = false;
    Shelf shelf;                // "See all" of one shelf, or a related list

    std::vector<Book> loans, reservations;
    bool loansLoaded = false;
    bool showReservations = false;

    // Search: e-books only (on by default, remembered) and facet filters.
    std::vector<Book> results;
    int resultsTotal = 0;
    std::string query;
    std::string queryType;                 // "" or the type a suggestion chose (creator, subject, title)
    std::vector<Suggestion> suggestions;   // while typing; shown instead of results
    bool ebooksOnly = true;
    biblo::json filters = biblo::json::object();

    Book title;
    bool titleLoaded = false;
    AccountInfo account;
    bool accountLoaded = false;
    std::vector<Message> messages;
    bool messagesLoaded = false;
    Message message;

    // Downloads by downloadKey(kind, work id): in flight, done or failed.
    // Drives the progress drawn on the button that started it.
    std::map<std::string, DownloadState> downloads;
    unsigned downloadGen = 0;
    // Settings > Downloads: every file saved on this device.
    std::vector<Download> downloadList;
    bool downloadListLoaded = false;
    Slot downloadListSlot;

    // "Borrow on whose card?" over the title page, on a shared device.
    struct Choice { Person person; std::string detail; };
    struct Chooser { bool open = false; bool reserve = false; std::vector<Choice> options; } chooser;
    // A panel over any screen: an explanation or a confirmation.
    struct Panel {
        bool open = false;
        std::string title, body;
        std::string qr;  // drawn as a QR code under the text, when set
        std::vector<std::pair<std::string, std::function<void()>>> actions;  // first = primary
    } panel;

    CoverCache covers;

    struct Hit { double x, y, w, h; std::function<void()> fn; };
    std::vector<Hit> hits;
};

extern App A;

void redraw();
// Shows a screen: clears the page, notice and overlays, shows its entries
// and starts its load. Screens that need a card go to Login when signed out.
void go(Screen s);
// go(), remembering the current screen for the back arrow.
void open(Screen s);
void goBack();

void showPanel(const std::string& title, const std::string& body,
               std::vector<std::pair<std::string, std::function<void()>>> actions);
// Several people signed in on this device.
bool shared();

// Who is signed in, read on a worker after anything that may change it.
struct Session {
    bool signedIn = false;
    std::string agency;
    std::vector<Person> people;
};
Session readSession();   // worker side: calls Core
void applySession(const Session& s);
