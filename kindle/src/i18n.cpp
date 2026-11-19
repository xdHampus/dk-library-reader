#include "i18n.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace {

std::string g_dataDir;
std::string g_choice = "auto";
bool g_danish = false;

bool localeIsDanish() {
    for (const char* var : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* v = getenv(var);
        if (v && *v) return std::string(v).rfind("da", 0) == 0;
    }
    return false;
}

void decide() {
    if (const char* env = getenv("BIBLO_LANG")) {
        std::string e = env;
        if (e.rfind("da", 0) == 0) { g_danish = true; return; }
        if (e.rfind("en", 0) == 0) { g_danish = false; return; }
    }
    if (g_choice == "da") g_danish = true;
    else if (g_choice == "en") g_danish = false;
    else g_danish = localeIsDanish();
}

// English -> Danish. Keys are exactly the strings passed to tr()/trf().
const std::unordered_map<std::string, std::string>& table() {
    static const std::unordered_map<std::string, std::string> t{
        // Tabs and headers
        {"Home", "Forside"}, {"Search", "Søg"}, {"My Loans", "Lån"}, {"Account", "Konto"},
        {"Page %1 of %2", "Side %1 af %2"},
        {"Contents", "Indhold"}, {"Reading settings", "Læseindstillinger"},
        {"Previous page", "Forrige side"}, {"Next page", "Næste side"},
        {"Text size", "Tekststørrelse"}, {"Smaller text", "Mindre tekst"}, {"Larger text", "Større tekst"},
        {"Opening the e-book…", "Åbner e-bogen…"}, {"Saving…", "Gemmer…"},
        {"Could not save the offline book.", "Den offline bog kunne ikke gemmes."},
        {"Could not open the e-book.", "E-bogen kunne ikke åbnes."},
        {"Loading…", "Indlæser…"}, {"See all (%1)", "Se alle (%1)"}, {"Nothing here.", "Her er ikke noget."},
        // Formats
        {"Ebook", "E-bog"}, {"Age %1", "Alder %1"}, {"Discover", "Opdag"}, {"Categories", "Kategorier"}, {"Nothing on this page right now.", "Intet her lige nu."}, {"Nothing in this category yet", "Intet i denne kategori endnu"}, {"This device", "Denne enhed"}, {"Help and support", "Hjælp og support"}, {"Audiobook", "Lydbog"}, {"Podcast", "Podcast"}, {"Other", "Andet"},
        {"Always available", "Kan altid lånes"},
        // Urgency and dates
        {"Expired", "Udløbet"}, {"Expires today", "Udløber i dag"}, {"Expires tomorrow", "Udløber i morgen"},
        {"Expires in %1 days", "Udløber om %1 dage"},  {"Today", "I dag"},
        // How loans work
        {"How loans work", "Sådan fungerer lån"},
                {"OK", "OK"},
        {"E-BOOKS", "E-BØGER"}, {"AUDIOBOOKS", "LYDBØGER"}, {"ALWAYS AVAILABLE", "ALTID TIL LÅN"},
        {"%1 borrowed", "%1 lånt"}, {"%1 left of %2", "%1 tilbage af %2"},
        // My Loans
        {"Loans (%1)", "Lån (%1)"}, {"Reservations (%1)", "Reserveringer (%1)"},
        {"Unpaid fees: %1", "Udestående betaling: %1"},
        {"Pay at your library or in the Biblo app.", "Betal på dit bibliotek eller i Biblo-appen."},
        {"Renewing…", "Fornyer…"}, {"Renew all", "Forny alle"}, {"Renew", "Forny"}, {"Return", "Aflever"},
        {"No loans right now.\nBorrow a book from Home or Search.", "Du har ingen lån lige nu.\nLån en bog fra Forside eller Søg."},
        {"No reservations.\nReserve a book that's out, and borrow it when it's your turn.",
         "Du har ingen reserveringer.\nReservér en bog, der er udlånt, og lån den, når det er din tur."},
        {"READY TO BORROW (%1)", "KLAR TIL LÅN (%1)"}, {"IN QUEUE (%1)", "I KØ (%1)"},
        {"Borrow by %1", "Lån senest %1"}, {"Ready to borrow", "Klar til lån"}, {"Borrow", "Lån"},
        {"Borrow it in the Biblo app for now", "Lån den i Biblo-appen indtil videre"},
        {"%1 ahead of you in the queue", "%1 foran dig i køen"}, {"Expected around %1", "Forventet omkring %1"},
        {"In the queue", "I kø"},
        // Search
        {"Nothing found for “%1”.", "Vi fandt ingen resultater for “%1”."},
        {"✓ E-books only", "✓ Kun e-bøger"}, {"E-books only", "Kun e-bøger"},
        {"Filters", "Tilpas"}, {"Filters (%1)", "Tilpas (%1)"},
        {"Search first, then narrow the results.", "Søg først, og tilpas så resultaterne."},
        {"%1 result", "%1 resultat"}, {"%1 results", "%1 resultater"},
        {"Searching…", "Søger…"}, {"RECENT SEARCHES", "SENESTE SØGNINGER"},
        {"Search the library by title, author or subject.", "Søg i biblioteket efter titel, forfatter eller emne."},
        {"Loading filters…", "Indlæser filtre…"}, {"Show results", "Vis resultater"}, {"Clear filters", "Nulstil"},
        {"Children or adults", "For børn / voksne"}, {"Author", "Forfatter"}, {"Age", "Alder"}, {"Clear", "Nulstil"},
        {"No filters for this search.", "Ingen filtre til denne søgning."}, {"Subject", "Emne"}, {"Title", "Titel"}, {"Fiction or non-fiction", "Fiktion / nonfiktion"},
        {"Genre", "Genre / form"}, {"Language", "Sprog"}, {"Subjects", "Emner"}, {"Year published", "Udgivelsesår"},
        {"Only titles that are always available", "Kun titler, der altid kan lånes"},
        {"Fiction", "Fiktion"}, {"Non-fiction", "Nonfiktion"}, {"For adults", "Til voksne"}, {"For children", "Til børn"},
        // Title actions
        {"Borrowed. It's on My Loans.", "Lånt. Den ligger under Lån."},
        {"Reserved. You'll get it when it's your turn.", "Reserveret. Du får den, når det er din tur."},
        {"%1 of %2 loans used", "%1 af %2 lån brugt"}, {"Returned.", "Afleveret."},
        {"Renewed. The loan runs 30 more days.", "Fornyet. Lånet løber 30 dage mere."},
        {"Renewed %1 loans.", "Du har fornyet %1 lån."},
        // Samples
        {"Downloading…", "Henter…"},
        {"Downloading the e-book…", "Henter e-bogen…"},
        {"This reading session has ended", "Læsesessionen er afsluttet."},
        {"Protected reading is awaiting provider approval", "Læsning af beskyttede lån afventer godkendelse."},
        {"Offline book", "Offlinebog"},
        {"Save offline", "Gem til offlinebrug"},
        {"Saved for offline reading", "Gemt til offline læsning"},
        {"Check with Biblo", "Tjek hos Biblo"},
        {"Connect to check whether this loan was renewed", "Gå online for at tjekke, om lånet blev fornyet."},
        {"Prev", "Forrige"},
        {"Next", "Næste"},
        {"Open this loan once in the Biblo app, then try again", "Åbn først lånet i Biblo-appen, og prøv igen"},
        {"The Biblo reader connection isn't configured", "Forbindelsen til Biblos læser er ikke sat op."},
        {"Couldn't sign in to the Biblo reader", "Kunne ikke logge ind i Biblos læser."},
        {"Couldn't download the e-book", "Kunne ikke hente e-bogen."},
        {"Couldn't open the downloaded e-book", "Kunne ikke åbne den hentede e-bog."},
        {"Couldn't convert the sample for the Kindle (see convert.log)", "Prøven kunne ikke konverteres til Kindle (se convert.log)"},
        {"Couldn't save the sample: %1", "Prøven kunne ikke gemmes: %1"},
        {"The sample is in your Kindle library.", "Prøven ligger i dit Kindle-bibliotek."},
        {"Sample saved as EPUB in documents/ (no Kindle converter installed).",
         "Prøven er gemt som EPUB i documents/ (ingen Kindle-konverter installeret)."},
        {"Sample", "Prøv"}, {"Sample ✓", "Prøve ✓"},
        // Title page
        {"You can borrow up to %1 e-books and %2 audiobooks at a time.\n\n"
         "A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.\n\n"
         "Some titles are always available (\"Bøger, du altid kan låne\"). They don't count toward your loans, but you can have at most %4 of them at once.\n\n"
         "If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.",
         "Du kan låne op til %1 e-bøger og %2 lydbøger ad gangen.\n\n"
         "Et lån varer %3 dage og udløber automatisk: du skal ikke aflevere noget. Når lånet udløber, er pladsen fri igen.\n\n"
         "Nogle bøger er markeret som \"Bøger, du altid kan låne\". De tæller ikke med i din lånekvote, men du kan højst låne %4 af dem ad gangen.\n\n"
         "Er alle eksemplarer udlånt, kan du reservere bogen. Når det er din tur, er den klar til lån i nogle dage."},
        {"E-book", "E-bog"}, {"On loan", "Lånt"}, {"Expires %1", "Udløber %1"}, {"Borrow it by %1", "Lån den senest %1"},
        {"It's your turn", "Det er din tur"}, {"%1 ahead of you", "%1 foran dig"},
        {"Doesn't count toward your loans", "Tæller ikke med i dine lån"},
        {"Uses one of your e-book loans", "Bruger et af dine e-bogslån"},
        {"Reserve to join the queue", "Reservér for at komme i kø"}, {"Read a sample", "Prøv"},
        {"Sample on your Kindle ✓", "Prøven er på din Kindle ✓"}, {"More about this book", "Mere om bogen"},
        {"Publisher", "Forlag"}, {"Series", "Serie"},
        {"Classification", "Emnetal"}, {"Audience", "Målgruppe"}, {"Extent", "Omfang"},
        {"Editions (%1)", "Udgaver (%1)"}, {"More by %1", "Mere af %1"}, {"Series: %1", "Serie: %1"},
        {"Readers also borrowed", "Anbefalinger"},
        {"On loan to %1 until %2", "Lånt af %1 til %2"}, {"On loan until %1", "Lånt til %1"},
        {"Read it in the Biblo app for now.", "Læs den i Biblo-appen indtil videre."},
        {"It ends by itself. Read it in the Biblo app for now.", "Lånet udløber af sig selv. Læs den i Biblo-appen indtil videre."},
        {"Reserved by %1", "Reserveret af %1"}, {"Reserved", "Reserveret"},
        {"Borrow it by %1.", "Lån den senest %1."}, {"It's your turn.", "Det er din tur."},
        {"%1 ahead of you in the queue.", "%1 foran dig i køen."}, {"Expected around %1.", "Forventet omkring %1."},
        {"You'll get it when it's your turn.", "Du får den, når det er din tur."},
        {"Not offered in your municipality", "Ikke tilgængelig i din kommune"},
        {"Biblo has this title, but your library doesn't lend it.", "Biblo har titlen, men dit bibliotek låner den ikke ud."},
        {"Not available as an ebook", "Findes ikke som e-bog"}, {"Biblo has this as %1 only.", "Biblo har den kun som %1."},
        {"Available to borrow", "Kan lånes"},
        {"Always available: doesn't count toward your loans.", "Kan altid lånes: tæller ikke med i din lånekvote."},
        {"Uses one of your ebook loans.", "Bruger et af dine e-bogslån."},
        {"Borrowing from the Kindle isn't available yet. Borrow it in the Biblo app.",
         "Lån fra Kindle er ikke muligt endnu. Lån den i Biblo-appen."},
        {"All copies are out", "Alle eksemplarer er udlånt"},
        {"Reserve it and borrow it when it's your turn.", "Reservér den, og lån den, når det er din tur."},
        {"Can't be borrowed right now", "Kan ikke lånes lige nu"},
        {"Read", "Læs"}, {"Returning…", "Afleverer…"}, {"Borrowing…", "Låner…"},
        {"On your list", "✓ Huskeliste"}, {"Want to read", "Huskeliste"},
        {"Reserving…", "Reserverer…"}, {"Reserve", "Reservér"}, {"About this book", "Om bogen"},
        // Account
        {"People on this Kindle", "Personer på denne Kindle"}, {"Active", "Aktiv"}, {"Switch  ›", "Skift  ›"},
        {"Add another person", "Tilføj en person"},
        {"Library card", "Lånerkort"}, {"Name", "Navn"}, {"Card", "Kort"}, {"card", "kort"}, {"Library", "Bibliotek"},
        {"Borrowing", "Lån"}, {"E-book loans", "E-bogslån"}, {"Audiobook loans", "Lydbogslån"},
        {"%1 of %2", "%1 af %2"}, {"Reservations", "Reserveringer"},
        {"More", "Mere"}, {"Messages", "Beskeder"}, {"%1 new  ›", "%1 nye  ›"}, {"Settings", "Indstillinger"},
        {"Sign out %1", "Log %1 ud"}, {"Sign out", "Log ud"},
        {"Demo accounts: sign-in and borrowing are simulated in this build.",
         "Demokonti: login og lån er simuleret i denne version."},
        {"Borrow “%1” on whose card?", "Lån “%1” på hvis kort?"},
        {"Reserve “%1” on whose card?", "Reservér “%1” på hvis kort?"}, {"Cancel", "Annuller"},
        // Sign-in
        {"Add a person", "Tilføj en person"},
        {"Sign in with another library card. Everyone stays signed in, and you switch between people on the Account page.",
         "Log ind med et andet lånerkort. Alle forbliver logget ind, og du skifter mellem personer under Konto."},
        {"Sign in with your library card to borrow ebooks from Danish public libraries.",
         "Log ind med dit lånerkort for at låne e-bøger fra danske folkebiblioteker."},
        {"Card number or CPR", "Cpr- eller lånernummer"}, {"PIN", "Pinkode"},
        {"Choose your library", "Vælg dit bibliotek"}, {"Signing in…", "Logger ind…"}, {"Sign in", "Log ind"},
        {"Demo build: sign-in is simulated, nothing is sent to the library.",
         "Demoversion: login er simuleret, intet sendes til biblioteket."},
        {"Your card number and PIN go only to your library's login. The PIN is never stored.",
         "Dit lånernummer og din pinkode sendes kun til bibliotekernes login. Pinkoden gemmes aldrig."},
        {"Choose your library first.", "Vælg dit bibliotek først."},
        {"Enter your card number and PIN.", "Indtast dit lånernummer og din pinkode."},
        // Messages
        {"No messages from your library.", "Du har ingen beskeder."}, {"Message", "Besked"},
        {"Delete message", "Slet besked"}, {"Delete this message?", "Slet beskeden?"},
        {"It's removed from your messages on every device.", "Den slettes fra dine beskeder på alle enheder."},
        {"Delete", "Slet"},
        // Editions
        {"%1 pages", "%1 sider"}, {"Edition %1", "Udgave %1"}, {"ISBN %1", "ISBN %1"},
        // Settings
        {"Your changes are saved.", "Dine ændringer er gemt."},
        {"Change library?", "Skift bibliotek?"},
        {"Your library decides what you can borrow. Changing it signs everyone on this Kindle out; sign in again with a card from the new library.",
         "Dit bibliotek bestemmer, hvad du kan låne. Når du skifter, bliver alle på denne Kindle logget ud; log ind igen med et kort fra det nye bibliotek."},
        {"Change library", "Skift bibliotek"},
        {"My details", "Mine data"}, {"Email", "E-mail"}, {"Add  ›", "Tilføj  ›"},
        {"Email reminders", "Påmindelser på mail"}, {"On", "Til"}, {"Off", "Fra"},
        {"When a reservation is ready or a loan is ending", "Når en reservering er klar, eller et lån udløber"},
        {"Phone", "Telefon"}, {"SMS reminders", "Påmindelser på sms"}, {"Security", "Sikkerhed"},
        {"Change PIN", "Skift pinkode"}, {"Help", "Hjælp"}, {"Help & support", "Hjælp & support"}, {"About", "Om"},
        {"Automatic (%1)", "Automatisk (%1)"}, {"Dansk", "Dansk"}, {"English", "English"},
        {"Phone number", "Telefonnummer"},
        {"Your library uses it to remind you when a reservation is ready or a loan is ending.",
         "Biblioteket bruger den til at minde dig om, når en reservering er klar, eller et lån udløber."},
        {"Your library can text you when a reservation is ready or a loan is ending.",
         "Biblioteket kan sende dig en sms, når en reservering er klar, eller et lån udløber."},
        {"Email address", "E-mailadresse"}, {"Send reminders by email", "Send påmindelser på mail"},
        {"Send reminders by SMS", "Send påmindelser på sms"}, {"Save", "Gem"},
        {"Remove email", "Slet e-mail"}, {"Remove phone number", "Slet telefonnummer"},
        {"Remove your email?", "Slet e-mailadresse?"}, {"Remove your phone number?", "Slet telefonnummer?"},
        {"You'll no longer get reminders by email, for example when a reservation is ready.",
         "Du får ikke længere påmindelser på mail, fx når en reservering er klar."},
        {"You'll no longer get reminders by SMS, for example when a reservation is ready.",
         "Du får ikke længere påmindelser på sms, fx når en reservering er klar."},
        {"Remove", "Slet"}, {"Your email is removed.", "Din e-mailadresse er slettet."},
        {"Your phone number is removed.", "Dit telefonnummer er slettet."},
        {"Enter a valid email address.", "Indtast en gyldig e-mailadresse."},
        {"Enter a valid phone number.", "Indtast et gyldigt telefonnummer."},
        {"Enter your current PIN.", "Indtast din nuværende pinkode."},
        {"The new PIN must be %1 to 16 digits.", "Den nye pinkode skal være mellem %1 og 16 cifre."},
        {"The new PINs aren't the same.", "De nye pinkoder skal være ens."},
        {"Wrong current PIN.", "Forkert pinkode."},
        {"Your PIN is saved. Use it next time you sign in.", "Din pinkode er gemt. Brug den, næste gang du logger ind."},
        {"The PIN you sign in with at %1. It must be %2 to 16 digits.",
         "Pinkoden, du logger ind med hos %1. Den skal være mellem %2 og 16 cifre."},
        {"your library", "dit bibliotek"}, {"Current PIN", "Nuværende pinkode"}, {"New PIN", "Ny pinkode"},
        {"Repeat new PIN", "Gentag pinkode"}, {"Save PIN", "Gem pinkode"},
        // Help (the first two are libbiblo's own text)
        {"Help with Biblo", "Hjælp til Biblo"},
        {"Problems or questions about Biblo? Det Digitale Folkebibliotek's support answers them.",
         "Problemer eller spørgsmål om Biblo? Det Digitale Folkebiblioteks support besvarer dem."},
        {"Contact support (open on a phone or computer)", "Kontakt support (åbn på en telefon eller computer)"},
        {"Service status", "Driftsstatus"},
        {"This Kindle app isn't made by Det Digitale Folkebibliotek; for problems with the app itself, the support desk may not be able to help.",
         "Denne Kindle-app er ikke lavet af Det Digitale Folkebibliotek; ved problemer med selve appen kan supporten måske ikke hjælpe."},
        // Errors (trError)
        {"Wrong card number or PIN.", "Forkert lånernummer eller pinkode."},
        {"Couldn't reach the library. Check the wifi connection.", "Kunne ikke få forbindelse til biblioteket. Tjek wifi-forbindelsen."},
        {"That isn't in the offline demo data.", "Det findes ikke i demodataene."},
        {"Sign in first.", "Log ind først."},
        {"That isn't possible from the Kindle yet. Use the Biblo app.", "Det kan endnu ikke lade sig gøre fra Kindle. Brug Biblo-appen."},
        {"You've used all your loans for now.", "Din lånekvote er opbrugt."},
        {"You already have this on loan.", "Du har allerede lånt den."},
        {"You've already reserved this.", "Du har allerede reserveret den."},
        {"Couldn't find it.", "Den kunne ikke findes."},
        {"The library didn't accept that.", "Biblioteket afviste det."},
        {"This loan can't be renewed.", "Lånet kan ikke fornys."},
        {"Sign-in failed. Try again later.", "Login mislykkedes. Prøv igen senere."},
        {"The library doesn't allow this.", "Biblioteket tillader ikke dette."},
        {"The library's service isn't answering properly. Try again later.",
         "Bibliotekets tjeneste svarer ikke korrekt. Prøv igen senere."},
        {"Something went wrong.", "Noget gik galt."},
        {"It's available now, borrow it instead.", "Den kan lånes nu, så lån den i stedet."},
        // Months for dates
        {"Jan", "jan."}, {"Feb", "feb."}, {"Mar", "mar."}, {"Apr", "apr."}, {"May", "maj"}, {"Jun", "jun."},
        {"Jul", "jul."}, {"Aug", "aug."}, {"Sep", "sep."}, {"Oct", "okt."}, {"Nov", "nov."}, {"Dec", "dec."},
        {"unknown", "ukendt"},
    };
    return t;
}

}  // namespace

namespace i18n {

void init(const std::string& dataDir) {
    g_dataDir = dataDir;
    g_choice = "auto";
    if (FILE* f = fopen((dataDir + "/language").c_str(), "r")) {
        char buf[16] = {0};
        if (fgets(buf, sizeof buf, f)) {
            std::string c = buf;
            while (!c.empty() && (c.back() == '\n' || c.back() == ' ')) c.pop_back();
            if (c == "da" || c == "en" || c == "auto") g_choice = c;
        }
        fclose(f);
    }
    decide();
}

bool danish() { return g_danish; }
std::string choice() { return g_choice; }
bool forcedByEnv() { return getenv("BIBLO_LANG") != nullptr; }

void setChoice(const std::string& c) {
    g_choice = c;
    if (FILE* f = fopen((g_dataDir + "/language").c_str(), "w")) {
        fputs((c + "\n").c_str(), f);
        fclose(f);
    }
    decide();
}

}  // namespace i18n

std::string tr(const char* en) {
    if (!g_danish) return en;
    auto it = table().find(en);
    return it == table().end() ? std::string(en) : it->second;
}

std::string trf(const char* en, std::initializer_list<std::string> args) {
    std::string s = tr(en);
    int i = 1;
    for (const auto& a : args) {
        std::string key = "%" + std::to_string(i++);
        size_t p = 0;
        while ((p = s.find(key, p)) != std::string::npos) { s.replace(p, key.size(), a); p += a.size(); }
    }
    return s;
}

std::string trf(const char* en, std::initializer_list<long long> args) {
    std::string s = tr(en);
    int i = 1;
    for (long long n : args) {
        std::string key = "%" + std::to_string(i++), a = std::to_string(n);
        size_t p = 0;
        while ((p = s.find(key, p)) != std::string::npos) { s.replace(p, key.size(), a); p += a.size(); }
    }
    return s;
}

std::string trError(const std::string& code, const std::string& fallback) {
    // English keeps the library's own, more specific wording.
    if (!g_danish && !fallback.empty()) return fallback;
    static const std::unordered_map<std::string, const char*> byCode{
        {"wrong_credentials", "Wrong card number or PIN."},
        {"network", "Couldn't reach the library. Check the wifi connection."},
        {"offline", "That isn't in the offline demo data."},
        {"unauthorized", "Sign in first."},
        {"unsupported", "That isn't possible from the Kindle yet. Use the Biblo app."},
        {"quota", "You've used all your loans for now."},
        {"already_loaned", "You already have this on loan."},
        {"already_reserved", "You've already reserved this."},
        {"not_found", "Couldn't find it."},
        {"rejected", "The library didn't accept that."},
        {"not_renewable", "This loan can't be renewed."},
        {"no_library", "Choose your library first."},
        {"login_failed", "Sign-in failed. Try again later."},
        {"forbidden", "The library doesn't allow this."},
        {"server", "The library's service isn't answering properly. Try again later."},
        {"available", "It's available now, borrow it instead."},
    };
    auto it = byCode.find(code);
    if (it != byCode.end()) return tr(it->second);
    return fallback.empty() ? tr("Something went wrong.") : tr(fallback.c_str());
}

std::string possessive(const std::string& name) {
    if (!g_danish) return name + "'s";
    // Danish adds -s, or an apostrophe after s, x and z.
    char last = name.empty() ? 0 : name.back();
    return name + (last == 's' || last == 'x' || last == 'z' ? "'" : "s");
}
