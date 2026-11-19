// Account: the people on the device, the card and quotas; messages;
// settings with contact details, reminders, PIN, library, language and help.
#include <optional>

#include "app.h"
#include "draw.h"
#include "i18n.h"
#include "rows.h"
#include "screens.h"
#include "text.h"

// The contact form: which detail it edits ("email" or "phone") and its reminder switch.
static std::string editKind;
static bool editNotify = true;
// libbiblo's help document.
static biblo::json help = biblo::json::object();
static Slot helpSlot;

static void openMessages() { open(Screen::Messages); }
static void openSettings() { open(Screen::Settings); }

void enterMessages() {
    unsigned g = A.messagesSlot.start();
    async<std::vector<Message>>([](std::string& e) { return A.core->messages(e); },
        [g](std::vector<Message> m, std::string e) {
            if (!A.messagesSlot.finish(g, e)) return;
            A.messages = std::move(m);
            A.messagesLoaded = e.empty();
            redraw();
        });
}

void enterMessage() {
    if (A.message.seen) return;
    std::string id = A.message.id;
    A.message.seen = true;
    A.accountLoaded = false;  // the unread count changes
    async<bool>([id](std::string& e) { return !A.core->call("message_seen", {{"id", id}}, e).is_null(); },
                [](bool, std::string) {});
}

void enterHelp() {
    unsigned g = helpSlot.start();
    async<biblo::json>([](std::string& e) { return A.core->call("help", biblo::json::object(), e); },
        [g](biblo::json h, std::string e) {
            if (!helpSlot.finish(g, e)) return;
            if (h.is_object()) help = h;
            redraw();
        });
}

void drawAccount(cairo_t* cr) {
    header(cr, tr("Account"), false);
    if (!A.accountLoaded) { centerMessage(cr, A.accountSlot.loading ? tr("Loading…") : A.accountSlot.err); return; }
    const AccountInfo& a = A.account;
    bool many = shared();
    std::vector<Row> rows;
    if (a.feesOutstanding > 0)
        rows.push_back(banner(trf("Unpaid fees: %1", {kroner(a.feesOutstanding)}), tr("Pay at your library or in the Biblo app.")));
    auto addPerson = []() { A.addingPerson = true; A.back = {Screen::Account}; go(Screen::Login); };
    if (many) {
        // Everyone on this device; tap a name to switch, no PIN.
        rows.push_back(header_(tr("People on this Kindle")));
        for (const auto& p : A.people) {
            Person copy = p;
            rows.push_back(setting(p.name, p.active ? tr("Active") : tr("Switch  ›"), p.active || A.busy ? std::function<void()>() : [copy]() {
                A.busy = true;
                async<Session>([id = copy.id](std::string& e) { A.core->switchTo(id, e); return readSession(); },
                    [](Session s, std::string e) {
                        A.busy = false;
                        applySession(s);
                        A.accountLoaded = false;
                        A.loansLoaded = false;
                        if (A.screen != Screen::Account) return;
                        go(Screen::Account);
                        A.status = e;
                    });
            }));
        }
        rows.push_back(setting(tr("Add another person"), "+", addPerson));
        rows.push_back(header_(possessive(a.name) + " " + tr("card")));
    } else {
        rows.push_back(header_(tr("Library card")));
        if (!a.name.empty()) rows.push_back(setting(tr("Name"), a.name));
    }
    rows.push_back(setting(tr("Card"), a.cardMasked));
    rows.push_back(setting(tr("Library"), a.libraryName));
    rows.push_back(header_(tr("Borrowing")));
    rows.push_back(setting(tr("E-book loans"), trf("%1 of %2", {(long long)a.ebookLoansUsed, (long long)a.ebookLoansMax}),
                           []() { A.back.clear(); A.showReservations = false; go(Screen::Loans); }));
    rows.push_back(setting(tr("Audiobook loans"), trf("%1 of %2", {(long long)a.audioLoansUsed, (long long)a.audioLoansMax})));
    rows.push_back(setting(tr("Always available"), trf("%1 of %2", {(long long)a.blueUsed, (long long)a.blueMax}), showHowLoansWork));
    rows.push_back(setting(tr("Reservations"), trf("%1 of %2", {(long long)a.reservations, (long long)a.maxReservations}),
                           []() { A.back.clear(); A.showReservations = true; go(Screen::Loans); }));
    rows.push_back(setting(tr("Want to read"), std::to_string(a.wantToRead)));
    rows.push_back(header_(tr("More")));
    rows.push_back(setting(tr("Messages"), a.unreadMessages > 0 ? trf("%1 new  ›", {(long long)a.unreadMessages}) : "", openMessages));
    rows.push_back(setting(tr("Settings"), "", openSettings));
    if (!many) rows.push_back(setting(tr("Add another person"), "+", addPerson));
    std::string id = a.id;
    rows.push_back(buttonRow(many ? trf("Sign out %1", {firstName(a.name)}) : tr("Sign out"), [id]() {
        if (A.busy) return;
        A.busy = true;
        async<Session>([id](std::string&) { A.core->logout(id); return readSession(); },
            [](Session s, std::string) {
                A.busy = false;
                applySession(s);
                A.loans.clear(); A.loansLoaded = false; A.accountLoaded = false;
                if (A.screen == Screen::Account) go(A.signedIn ? Screen::Account : Screen::Login);
            });
    }));
    if (A.core->mocked()) rows.push_back(note(tr("Demo accounts: sign-in and borrowing are simulated in this build.")));
    drawRows(cr, rows, contentTop() + px(10));
}

static std::string shortDate(int64_t t) {
    int d = daysLeft(t);
    if (d == 0 && t <= time(nullptr)) return tr("Today");
    return formatDate(t);
}

void drawMessages(cairo_t* cr) {
    header(cr, tr("Messages"), true);
    if (!A.messagesLoaded) { centerMessage(cr, A.messagesSlot.loading ? tr("Loading…") : A.messagesSlot.err); return; }
    if (A.messages.empty()) { centerMessage(cr, tr("No messages from your library.")); return; }
    double y = contentTop() + px(10), rowH = px(160);
    PageSpan span = paginate((int)A.messages.size(), (int)((contentBottom() - y) / rowH));
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN);
    for (int i = span.from; i < span.to; ++i) {
        const Message& m = A.messages[i];
        double tx = x + px(36);
        if (!m.seen) {
            cairo_set_source_rgb(cr, 0, 0, 0);
            cairo_new_sub_path(cr);
            cairo_arc(cr, x + px(10), y + px(48), px(10), 0, 2 * M_PI);
            cairo_fill(cr);
        }
        std::string date = shortDate(m.created);
        double dw = textWidth(cr, date, TEXT_XS, false);
        text(cr, tx, y + px(28), m.title, TEXT_L, !m.seen, 0, w - px(36) - dw - px(30), 1);
        text(cr, x + w - dw, y + px(34), date, TEXT_XS, false, 0.4);
        text(cr, tx, y + px(84), m.body, TEXT_S, false, 0.35, w - px(36), 1);
        Message copy = m;
        hit(0, y, A.W, rowH, [copy]() {
            A.message = copy;
            open(Screen::Message);
        });
        y += rowH;
        rule(cr, x, y - px(2), w, 0.85);
    }
    pager(cr, span.pages);
}

void drawMessage(cairo_t* cr) {
    header(cr, tr("Message"), true);
    const Message& m = A.message;
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(40);
    y += text(cr, x, y, m.title, 44, true, 0, w, 3) + px(14);
    y += text(cr, x, y, formatDate(m.created), TEXT_S, false, 0.4) + px(40);
    y += text(cr, x, y, m.body, 32, false, 0.1, w, 18) + px(60);
    std::string id = m.id;
    button(cr, x, y, w, px(104), tr("Delete message"), false, [id]() {
        showPanel(tr("Delete this message?"), tr("It's removed from your messages on every device."), {
            {tr("Delete"), [id]() {
                A.busy = true;
                async<bool>([id](std::string& e) {
                    return !A.core->call("delete_messages", {{"ids", biblo::json::array({id})}}, e).is_null();
                }, [id](bool, std::string e) {
                    A.busy = false;
                    A.messagesLoaded = false;
                    A.accountLoaded = false;
                    if (A.screen != Screen::Message || A.message.id != id) return;
                    goBack();
                    A.status = e;
                });
            }},
            {tr("Cancel"), nullptr}});
    });
}

void editContact(const std::string& kind) {
    editKind = kind;
    const AccountInfo& a = A.account;
    editNotify = kind == "email" ? (a.hasEmail ? a.emailNotify : true) : (a.hasPhone ? a.phoneNotify : true);
    gtk_entry_set_text(GTK_ENTRY(A.editEntry), (kind == "email" ? a.email : a.phone).c_str());
    A.back.push_back(Screen::Settings);
    go(Screen::EditContact);
}

// Sends a contact change, then reads the account back. done(err) runs on
// the main loop with A.account already updated on success.
static void updateContact(biblo::json change, std::function<void(const std::string&)> done) {
    A.busy = true;
    redraw();
    async<std::optional<AccountInfo>>([change](std::string& e) -> std::optional<AccountInfo> {
        if (A.core->call("update_contact", change, e).is_null()) return std::nullopt;
        std::string ae;
        AccountInfo a = A.core->account(ae);
        if (!ae.empty()) return std::nullopt;
        return a;
    }, [done](std::optional<AccountInfo> a, std::string e) {
        A.busy = false;
        if (a) { A.account = *a; A.accountLoaded = true; }
        else if (e.empty()) A.accountLoaded = false;  // changed, but not read back: reread on the next visit
        done(e);
    });
}

static void toggleNotify(const std::string& kind, bool on) {
    if (A.busy) return;
    updateContact({{kind == "email" ? "emailNotify" : "phoneNotify", on}}, [](const std::string& e) {
        if (A.screen != Screen::Settings) return;
        A.status = e.empty() ? tr("Your changes are saved.") : e;
        redraw();
    });
}

void confirmChangeLibrary() {
    showPanel(tr("Change library?"),
              tr("Your library decides what you can borrow. Changing it signs everyone on this Kindle out; sign in again with a card from the new library."),
              {{tr("Change library"), []() {
                    A.busy = true;
                    async<Session>([](std::string&) {
                        for (const auto& p : A.core->people()) A.core->logout(p.id);
                        return readSession();
                    }, [](Session s, std::string) {
                        A.busy = false;
                        applySession(s);
                        A.loans.clear(); A.loansLoaded = false; A.accountLoaded = false;
                        A.back = {Screen::Login};
                        go(Screen::Libraries);
                    });
                }},
               {tr("Cancel"), nullptr}});
}

// Automatic (follows the Kindle) -> Dansk -> English -> Automatic.
static void cycleLanguage() {
    std::string c = i18n::choice();
    i18n::setChoice(c == "auto" ? "da" : c == "da" ? "en" : "auto");
    redraw();
}

static std::string languageLabel() {
    std::string current = i18n::danish() ? "Dansk" : "English";
    if (i18n::forcedByEnv() || i18n::choice() != "auto") return current;
    return trf("Automatic (%1)", {current});
}

void drawSettings(cairo_t* cr) {
    header(cr, tr("Settings"), true);
    if (!A.accountLoaded) { centerMessage(cr, A.accountSlot.loading ? tr("Loading…") : A.accountSlot.err); return; }
    const AccountInfo& a = A.account;
    std::vector<Row> rows;
    rows.push_back(header_(tr("My details")));
    rows.push_back(setting(tr("Email"), a.hasEmail ? a.email : tr("Add  ›"), []() { editContact("email"); }));
    if (a.hasEmail) rows.push_back(setting(tr("Email reminders"), a.emailNotify ? tr("On") : tr("Off"), [on = a.emailNotify]() { toggleNotify("email", !on); },
                                           tr("When a reservation is ready or a loan is ending")));
    rows.push_back(setting(tr("Phone"), a.hasPhone ? a.phone : tr("Add  ›"), []() { editContact("phone"); }));
    if (a.hasPhone) rows.push_back(setting(tr("SMS reminders"), a.phoneNotify ? tr("On") : tr("Off"), [on = a.phoneNotify]() { toggleNotify("phone", !on); }));
    rows.push_back(header_(tr("Security")));
    rows.push_back(setting(tr("Change PIN"), "", []() { open(Screen::ChangePin); }));
    rows.push_back(header_(tr("This device")));
    rows.push_back(setting(tr("Change library"), a.libraryName, confirmChangeLibrary));
    rows.push_back(setting(tr("Downloads"), "", []() { open(Screen::Downloads); }));
    rows.push_back(setting(tr("Language"), languageLabel(), i18n::forcedByEnv() ? std::function<void()>() : cycleLanguage));
    // The version under Help, so the page holds on one screen.
    rows.push_back(setting(tr("Help and support"), "", []() { open(Screen::Help); },
                           std::string("Biblo for Kindle ") + APP_VERSION + " · libbiblo " + biblo::version()));
    if (!A.status.empty()) rows.push_back(note(A.status));
    drawRows(cr, rows, contentTop() + px(10));
}

static void formField(cairo_t* cr, double x, double& y, double w, const std::string& label, GtkWidget* entry) {
    text(cr, x, y, label, TEXT_M, true);
    y += px(54);
    roundRect(cr, x, y, w, px(100), px(14));
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_set_line_width(cr, px(3));
    cairo_stroke(cr);
    gtk_fixed_move(GTK_FIXED(A.fixed), entry, (int)(x + px(28)), (int)(y + px(18)));
    gtk_widget_set_size_request(entry, (int)(w - px(56)), (int)px(64));
    y += px(140);
}

void saveContact() {
    std::string v = gtk_entry_get_text(GTK_ENTRY(A.editEntry));
    bool email = editKind == "email";
    if (email && v.find('@') == std::string::npos) { A.status = tr("Enter a valid email address."); redraw(); return; }
    if (!email) {
        int digits = 0;
        for (char c : v) { if (isdigit((unsigned char)c)) ++digits; else if (c != '+' && c != ' ') digits = -100; }
        if (digits < 8) { A.status = tr("Enter a valid phone number."); redraw(); return; }
    }
    if (A.busy) return;
    updateContact({{editKind, v}, {email ? "emailNotify" : "phoneNotify", editNotify}}, [](const std::string& e) {
        if (A.screen != Screen::EditContact) return;
        if (!e.empty()) { A.status = e; redraw(); return; }
        goBack();
        A.status = tr("Your changes are saved.");
        redraw();
    });
}

void drawEditContact(cairo_t* cr) {
    bool email = editKind == "email";
    header(cr, email ? tr("Email") : tr("Phone number"), true);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(50);
    y += text(cr, x, y, email ? tr("Your library uses it to remind you when a reservation is ready or a loan is ending.")
                              : tr("Your library can text you when a reservation is ready or a loan is ending."),
              TEXT_M, false, 0.3, w, 3) + px(40);
    formField(cr, x, y, w, email ? tr("Email address") : tr("Phone number"), A.editEntry);
    text(cr, x, y + px(30), email ? tr("Send reminders by email") : tr("Send reminders by SMS"), TEXT_L, true);
    std::string v = editNotify ? tr("On") : tr("Off");
    text(cr, x + w - textWidth(cr, v, 32, false), y + px(32), v, 32, false, 0.2);
    hit(0, y, A.W, px(ROW_SETTING), []() { editNotify = !editNotify; redraw(); });
    y += px(ROW_SETTING);
    rule(cr, x, y - px(2), w, 0.85);
    y += px(40);
    button(cr, x, y, w, px(104), tr("Save"), true, saveContact);
    y += px(130);
    bool exists = email ? A.account.hasEmail : A.account.hasPhone;
    if (exists) {
        button(cr, x, y, w, px(104), email ? tr("Remove email") : tr("Remove phone number"), false, [email]() {
            showPanel(email ? tr("Remove your email?") : tr("Remove your phone number?"),
                      email ? tr("You'll no longer get reminders by email, for example when a reservation is ready.")
                            : tr("You'll no longer get reminders by SMS, for example when a reservation is ready."),
                      {{tr("Remove"), [email]() {
                            updateContact({{email ? "email" : "phone", ""}}, [email](const std::string& e) {
                                if (A.screen != Screen::EditContact) return;
                                goBack();
                                A.status = e.empty() ? (email ? tr("Your email is removed.") : tr("Your phone number is removed.")) : e;
                                redraw();
                            });
                        }},
                       {tr("Cancel"), nullptr}});
        });
        y += px(130);
    }
    if (!A.status.empty()) text(cr, x, y, A.status, TEXT_M, true, 0, w, 2);
}

void savePin() {
    std::string oldPin = gtk_entry_get_text(GTK_ENTRY(A.pinOldEntry));
    std::string a = gtk_entry_get_text(GTK_ENTRY(A.pinNewEntry)), b = gtk_entry_get_text(GTK_ENTRY(A.pinNew2Entry));
    auto digits = [](const std::string& p) { return !p.empty() && p.find_first_not_of("0123456789") == std::string::npos; };
    int min = A.account.pinLength > 0 ? A.account.pinLength : 4;
    if (oldPin.empty()) { A.status = tr("Enter your current PIN."); redraw(); return; }
    if (!digits(a) || (int)a.size() < min || a.size() > 16) {
        A.status = trf("The new PIN must be %1 to 16 digits.", {(long long)min}); redraw(); return;
    }
    if (a != b) { A.status = tr("The new PINs aren't the same."); redraw(); return; }
    if (A.busy) return;
    for (GtkWidget* w : {A.pinOldEntry, A.pinNewEntry, A.pinNew2Entry}) gtk_entry_set_text(GTK_ENTRY(w), "");
    A.busy = true;
    redraw();
    // The error code picks the message; the worker reports it in place of a value.
    async<std::string>([oldPin, a](std::string& e) {
        std::string code;
        A.core->call("change_pin", {{"old", oldPin}, {"new", a}}, e, &code);
        return code;
    }, [](std::string code, std::string e) {
        A.busy = false;
        if (A.screen != Screen::ChangePin) return;
        if (!e.empty()) { A.status = code == "wrong_credentials" ? tr("Wrong current PIN.") : e; redraw(); return; }
        goBack();
        A.status = tr("Your PIN is saved. Use it next time you sign in.");
        redraw();
    });
}

void drawChangePin(cairo_t* cr) {
    header(cr, tr("Change PIN"), true);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(50);
    int min = A.account.pinLength > 0 ? A.account.pinLength : 4;
    y += text(cr, x, y, trf("The PIN you sign in with at %1. It must be %2 to 16 digits.",
                            {A.account.libraryName.empty() ? tr("your library") : A.account.libraryName, std::to_string(min)}),
              TEXT_M, false, 0.3, w, 3) + px(40);
    formField(cr, x, y, w, tr("Current PIN"), A.pinOldEntry);
    formField(cr, x, y, w, tr("New PIN"), A.pinNewEntry);
    formField(cr, x, y, w, tr("Repeat new PIN"), A.pinNew2Entry);
    button(cr, x, y, w, px(104), tr("Save PIN"), true, savePin);
    y += px(140);
    if (!A.status.empty()) text(cr, x, y, A.status, TEXT_M, true, 0, w, 2);
}

void drawHelp(cairo_t* cr) {
    header(cr, tr("Help and support"), true);
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(50);
    // libbiblo's help text is English; the known sentences have Danish versions.
    [[maybe_unused]] static const char* const libbibloHelp[] = {
        N_("Problems or questions about Biblo? Det Digitale Folkebibliotek's support answers them.")};
    std::string title = tr(help.value("title", N_("Help with Biblo")).c_str());
    y += text(cr, x, y, title, 44, true, 0, w, 2) + px(24);
    y += text(cr, x, y, tr(help.value("text", "").c_str()), 32, false, 0.15, w, 6) + px(40);
    auto block = [&](const std::string& label, const std::string& value) {
        if (value.empty()) return;
        text(cr, x, y, label, TEXT_M, true);
        y += px(50);
        y += text(cr, x, y, value, TEXT_S, false, 0.3, w, 3) + px(36);
    };
    block(tr("Contact support (open on a phone or computer)"), help.value("url", ""));
    block(tr("Service status"), help.value("status", ""));
    text(cr, x, y + px(20), tr("This Kindle app isn't made by Det Digitale Folkebibliotek; for problems with the app itself, "
                               "the support desk may not be able to help."), TEXT_XS, false, 0.45, w, 3);
}

struct AccountData {
    AccountInfo account;
    Session session;
};

void loadAccount() {
    unsigned g = A.accountSlot.start();
    async<AccountData>([](std::string& e) {
        AccountData d;
        d.account = A.core->account(e);
        d.session = readSession();
        return d;
    }, [g](AccountData d, std::string e) {
        if (!A.accountSlot.finish(g, e)) return;
        applySession(d.session);
        A.account = d.account;
        A.accountLoaded = e.empty();
        redraw();
    });
}
