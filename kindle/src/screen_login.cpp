// Sign-in (or adding a person) and choosing the library.
#include <algorithm>

#include "app.h"
#include "draw.h"
#include "i18n.h"
#include "screens.h"

void drawLogin(cairo_t* cr) {
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    double y = px(200);
    y += text(cr, x, y, A.addingPerson ? tr("Add a person") : "Biblo", 72, true) + px(16);
    y += text(cr, x, y, A.addingPerson
                  ? tr("Sign in with another library card. Everyone stays signed in, and you switch between people on the Account page.")
                  : tr("Sign in with your library card to borrow ebooks from Danish public libraries."),
              32, false, 0.25, w, 3) + px(70);
    const char* labels[] = {N_("Library"), N_("Card number or CPR"), N_("PIN")};
    for (int i = 0; i < 3; ++i) {
        text(cr, x, y, tr(labels[i]), TEXT_M, true);
        y += px(54);
        roundRect(cr, x, y, w, px(100), px(14));
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_set_line_width(cr, px(3));
        cairo_stroke(cr);
        if (i == 0) {
            text(cr, x + px(30), y + px(28), A.libraryName.empty() ? tr("Choose your library") : A.libraryName, TEXT_L, false,
                 A.libraryName.empty() ? 0.45 : 0);
            icon(cr, Icon::Next, x + w - px(70), y + px(25), px(50));
            hit(x, y, w, px(100), []() { open(Screen::Libraries); });
        } else {
            GtkWidget* e = i == 1 ? A.cardEntry : A.pinEntry;
            gtk_fixed_move(GTK_FIXED(A.fixed), e, (int)(x + px(28)), (int)(y + px(18)));
            gtk_widget_set_size_request(e, (int)(w - px(56)), (int)px(64));
        }
        y += px(140);
    }
    y += px(20);
    button(cr, x, y, w, px(110), A.signingIn ? tr("Signing in…") : tr("Sign in"), true, doLogin, !A.signingIn);
    y += px(150);
    if (!A.status.empty()) text(cr, x, y, A.status, TEXT_M, true, 0, w, 3);
    std::string note = A.core->mocked()
        ? tr("Demo build: sign-in is simulated, nothing is sent to the library.")
        : tr("Your card number and PIN go only to your library's login. The PIN is never stored.");
    text(cr, x, A.H - px(140), note, TEXT_XS, false, 0.4, w, 2);
    if (!A.back.empty()) {
        icon(cr, Icon::Back, px(30), px(50), px(56), true);
        hit(0, 0, px(130), px(150), goBack);
    }
}

// Every Biblo library, loaded once.
static std::vector<Library> libraries;
static Slot librariesSlot;

void enterLibraries() {
    if (!libraries.empty() || librariesSlot.loading) return;
    unsigned g = librariesSlot.start();
    async<std::vector<Library>>([](std::string& e) { return A.core->libraries(e); },
        [g](std::vector<Library> l, std::string e) {
            if (!librariesSlot.finish(g, e)) return;
            libraries = std::move(l);
            redraw();
        });
}

void drawLibraries(cairo_t* cr) {
    header(cr, tr("Choose your library"), true);
    if (libraries.empty()) { centerMessage(cr, librariesSlot.loading ? tr("Loading…") : librariesSlot.err); return; }
    double y = contentTop();
    double rowH = px(110);
    PageSpan span = paginate((int)libraries.size(), (int)((contentBottom() - y) / rowH));
    const std::string& current = A.agency;
    for (int i = span.from; i < span.to; ++i) {
        const Library& l = libraries[i];
        bool sel = l.id == current;
        text(cr, px(MARGIN), y + px(30), l.name, TEXT_L, sel, 0, A.W - 2 * px(MARGIN) - px(80), 1);
        if (sel) icon(cr, Icon::Check, A.W - px(MARGIN) - px(50), y + px(30), px(48), true);
        Library copy = l;
        hit(0, y, A.W, rowH, [copy]() {
            if (A.busy) return;
            A.busy = true;
            async<Session>([id = copy.id](std::string& e) { A.core->setLibrary(id, e); return readSession(); },
                [copy](Session s, std::string err) {
                    A.busy = false;
                    applySession(s);
                    if (!err.empty()) { if (A.screen == Screen::Libraries) { A.status = err; redraw(); } return; }
                    A.libraryName = copy.name;
                    A.shelves.clear();
                    for (bool& l : A.homeLoaded) l = false;
                    for (Slot& sl : A.homeSlot) sl.cancel();
                    if (A.screen == Screen::Libraries) goBack();
                });
        });
        y += rowH;
        rule(cr, px(MARGIN), y - px(2), A.W - 2 * px(MARGIN), 0.88);
    }
    pager(cr, span.pages);
}

void doLogin() {
    std::string card = gtk_entry_get_text(GTK_ENTRY(A.cardEntry));
    std::string pin = gtk_entry_get_text(GTK_ENTRY(A.pinEntry));
    if (A.signingIn) return;
    if (A.agency.empty()) { A.status = tr("Choose your library first."); redraw(); return; }
    if (card.empty() || pin.empty()) { A.status = tr("Enter your card number and PIN."); redraw(); return; }
    A.signingIn = true;
    A.status.clear();
    redraw();
    async<Session>([card, pin](std::string& e) { A.core->login(card, pin, e); return readSession(); },
                       [](Session s, std::string err) {
                           A.signingIn = false;
                           applySession(s);
                           gtk_entry_set_text(GTK_ENTRY(A.pinEntry), "");
                           if (A.screen != Screen::Login) return;
                           if (!err.empty()) { A.status = err; redraw(); return; }
                           if (A.addingPerson) { A.addingPerson = false; A.back.clear(); A.accountLoaded = false; go(Screen::Account); return; }
                           if (!A.back.empty() && A.back.back() == Screen::Title) { A.back.pop_back(); go(Screen::Title); }
                           else { A.back.clear(); go(Screen::Loans); }
                       });
}
