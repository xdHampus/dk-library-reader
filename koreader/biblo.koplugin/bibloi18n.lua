--[[--
Danish and English for the plugin.

The source strings are English; `_` returns the Danish text when the plugin's
language is Danish, and otherwise hands the string to KOReader's gettext (so
English, or KOReader's own translation where one happens to exist). Templates
keep their %1 placeholders, so `T(_("Expires in %1 days"), 3)` works in both.

Language: the `biblo_language` setting ("auto", "da" or "en"); "auto" follows
KOReader's UI language. BIBLO_LANG in the environment overrides both (used by
the screenshot tool). Danish wording follows the official Biblo app where it
has a term: Lån, Reservér, Huskeliste, Udgaver, Emnetal, Beskeder, "Sådan
fungerer lån", "Bøger, du altid kan låne".
]]

local gettext = require("gettext")

local SETTING = "biblo_language"

local da = {
    ["Biblo"] = "Biblo",
    [ [[Borrow e-books and audiobooks from Danish public libraries through Biblo, the libraries' digital lending service (formerly eReolen).]] ] =
        [[Lån e-bøger og lydbøger fra de danske folkebiblioteker gennem Biblo, bibliotekernes digitale udlån (tidligere eReolen).]],
    ["Account"] = "Konto",
    ["Loading…"] = "Indlæser…",
    ["Your library"] = "Dit bibliotek",
    ["Library"] = "Bibliotek",
    ["Sign in with your library card"] = "Log ind med dit lånerkort",
    ["Demo mode: any card number and PIN opens a sample account. Nothing is sent to the library."] =
        "Demotilstand: ethvert kortnummer og pinkode åbner en prøvekonto. Intet sendes til biblioteket.",
    ["Person"] = "Person",
    ["%1 · switch ›"] = "%1 · skift ›",
    ["Unpaid fees"] = "Udestående betaling",
    ["%1's card"] = "%1s lånerkort",
    ["Your"] = "Dit",
    ["Card"] = "Kort",
    ["Borrowing"] = "Lån",
    ["E-books"] = "E-bøger",
    ["Audiobooks"] = "Lydbøger",
    ["%1 borrowed / %2 left"] = "%1 lånt / %2 tilbage",
    ["Always available"] = "Kan altid lånes",
    ["%1 of %2"] = "%1 af %2",
    ["Your shelf"] = "Min hylde",
    ["Loans"] = "Lån",
    ["Reservations"] = "Reserveringer",
    ["Want to read"] = "Huskeliste",
    ["Messages"] = "Beskeder",
    ["%1 new ›"] = "%1 nye ›",
    ["Settings"] = "Indstillinger",
    ["Tap a loan count to see how loans work."] = "Tryk på et lån for at se, hvordan lån fungerer.",
    ["Demo account: nothing is sent to the library."] = "Demokonto: intet sendes til biblioteket.",
    ["%1 ✓"] = "%1 ✓",
    ["Choose your library"] = "Vælg dit bibliotek",
    ["Sign in to %1"] = "Log ind på %1",
    ["Card number or CPR"] = "Lånernummer eller CPR",
    ["PIN"] = "Pinkode",
    ["Cancel"] = "Annuller",
    ["Sign in"] = "Log ind",
    ["Signed in."] = "Du er logget ind.",
    ["Sign %1 out of Biblo on this device? Everyone else stays signed in."] =
        "Log %1 ud af Biblo på denne enhed? Alle andre forbliver logget ind.",
    ["Sign out of Biblo on this device?"] = "Log ud af Biblo på denne enhed?",
    ["Sign out"] = "Log ud",
    ["Sign in on the Account tab to see this."] = "Log ind under Konto for at se dette.",
    ["Unpaid fees: %1 · see Account"] = "Udestående betaling: %1 · se Konto",
    ["Renew all renewable (%1)"] = "Forny alle (%1)",
    ["No loans right now"] = "Du har ingen lån.",
    ["%1 · %2"] = "%1 · %2",
    ["Renew"] = "Forny",
    ["Return"] = "Aflever",
    ["No reservations"] = "Du har ingen reserveringer.",
    ["Ready · borrow by %1"] = "Klar · lån senest %1",
    ["Ready to borrow"] = "Klar til lån",
    ["Borrow"] = "Lån",
    ["In queue · %1 ahead of you"] = "I kø · %1 foran dig",
    ["In queue · expected around %1"] = "I kø · kan lånes om ca. %1",
    ["In queue"] = "I kø",
    ["Reservations · %1 ready"] = "Reserveringer · %1 klar",
    ["Nothing on your want-to-read list"] = "Du har ikke tilføjet noget til din huskeliste endnu.",
    ["Switched to %1."] = "Skiftet til %1.",
    ["Add another person"] = "Tilføj en person",
    ["Who is reading?"] = "Hvem læser?",
    ["You have no messages"] = "Du har ingen beskeder",
    ["New"] = "Ny",
    ["Delete"] = "Slet",
    ["Close"] = "Luk",
    ["No unpaid fees"] = "Ingen udestående betalinger",
    ["Fee"] = "Gebyr",
    ["Since %1"] = "Siden %1",
    ["Fees are paid on your library's website, not in Biblo."] = "Gebyrer betales på dit biblioteks hjemmeside, ikke i Biblo.",
    ["My details"] = "Mine data",
    ["Email"] = "E-mail",
    ["Add ›"] = "Tilføj ›",
    ["Reminders by email: on"] = "Påmindelser på mail: til",
    ["Reminders by email: off"] = "Påmindelser på mail: fra",
    ["Phone"] = "Telefon",
    ["Reminders by text message: on"] = "Påmindelser på sms: til",
    ["Reminders by text message: off"] = "Påmindelser på sms: fra",
    ["Change PIN"] = "Skift pinkode",
    ["This device"] = "Denne enhed",
    ["Change library"] = "Skift bibliotek",
    ["Help and support"] = "Hjælp & support",
    ["Sign out %1"] = "Log %1 ud",
    ["Biblo for KOReader · libbiblo %1"] = "Biblo til KOReader · libbiblo %1",
    ["Your changes are saved."] = "Dine ændringer er gemt.",
    ["Email address"] = "E-mailadresse",
    ["Phone number"] = "Telefonnummer",
    ["Save"] = "Gem",
    ["Enter a valid email address."] = "Indtast en gyldig e-mailadresse.",
    ["Change email address"] = "Skift e-mailadresse",
    ["Change phone number"] = "Skift telefonnummer",
    ["Turn reminders off"] = "Slå påmindelser fra",
    ["Turn reminders on"] = "Slå påmindelser til",
    ["Remove email address"] = "Slet e-mailadresse",
    ["Remove phone number"] = "Slet telefonnummer",
    ["Remove it? You won't get reminders there any more, e.g. when a reservation is ready."] =
        "Slette den? Du får ikke længere påmindelser der, fx når en reservering er klar.",
    ["Remove"] = "Slet",
    ["Current PIN"] = "Nuværende pinkode",
    ["New PIN (%1 digits or more)"] = "Ny pinkode (mindst %1 cifre)",
    ["Repeat new PIN"] = "Gentag pinkode",
    ["Enter your current PIN."] = "Indtast din nuværende pinkode.",
    ["The new PIN must be %1 to 16 digits."] = "Den nye pinkode skal være mellem %1 og 16 cifre.",
    ["The new PINs don't match."] = "De nye pinkoder skal være ens.",
    ["Your PIN is saved."] = "Din pinkode er gemt.",
    ["Help"] = "Hjælp",
    ["%1\n\nSupport:\n%2\n\nService status:\n%3"] = "%1\n\nSupport:\n%2\n\nDriftsstatus:\n%3",
    ["Change library? Everyone on this device is signed out, and what Biblo offers can differ between municipalities."] =
        "Skifte bibliotek? Alle på denne enhed bliver logget ud, og Biblos udvalg kan variere mellem kommuner.",
    ["Something went wrong."] = "Noget gik galt.",
    ["Expired"] = "Udløbet",
    ["Expires today"] = "Udløber i dag",
    ["Expires tomorrow"] = "Udløber i morgen",
    ["Expires in %1 days"] = "Udløber om %1 dage",
    ["Expires %1"] = "Udløber %1",
    ["unknown"] = "ukendt",
    ["Nothing on this page right now."] = "Der er intet på denne side lige nu.",
    ["Front"] = "Forside",
    ["Search"] = "Søg",
    ["Sign in on the Account tab to borrow, reserve or keep a want-to-read list."] =
        "Log ind under Konto for at låne, reservere eller bruge huskelisten.",
    ["%1 · %2 of %3 loans used"] = "%1 · %2 af %3 lån brugt",
    ["How loans work"] = "Sådan fungerer lån",
    ["Downloading the sample…"] = "Henter prøven…",
    ["Downloading the e-book…"] = "Henter e-bogen…",
    ["This reading session has ended"] = "Læsesessionen er afsluttet.",
    ["Protected reading is awaiting provider approval"] = "Læsning af beskyttede lån afventer godkendelse.",
    ["Offline book"] = "Offlinebog",
    ["Save offline"] = "Gem til offlinebrug",
    ["Saved for offline reading"] = "Gemt til offline læsning",
    ["Check with Biblo"] = "Tjek hos Biblo",
    ["Connect to check whether this loan was renewed"] = "Gå online for at tjekke, om lånet blev fornyet.",
    ["Prev"] = "Forrige",
    ["Next"] = "Næste",
    ["Open this loan once in the Biblo app, then try again"] = "Åbn først lånet i Biblo-appen, og prøv igen",
    ["The Biblo reader connection isn't configured"] = "Forbindelsen til Biblos læser er ikke sat op.",
    ["Couldn't sign in to the Biblo reader"] = "Kunne ikke logge ind i Biblos læser.",
    ["Couldn't download the e-book"] = "Kunne ikke hente e-bogen.",
    ["Couldn't open the downloaded e-book"] = "Kunne ikke åbne den hentede e-bog.",
    ["Could not get a sample of “%1”:\n%2"] = "Kunne ikke hente en prøve af “%1”:\n%2",
    ["%1 pages"] = "%1 sider",
    ["Title"] = "Titel",
    ["Format"] = "Format",
    ["Original title"] = "Original titel",
    ["Edition"] = "Udgave",
    ["Year"] = "År",
    ["Publisher"] = "Forlag",
    ["Pages"] = "Sidetal",
    ["Length"] = "Omfang",
    ["Language"] = "Sprog",
    ["ISBN"] = "ISBN",
    ["Audience"] = "Målgruppe",
    ["Classification"] = "Emnetal",
    ["Contributors"] = "Medvirkende",
    ["Notes"] = "Noter",
    ["Editions of %1"] = "Udgaver af %1",
    ["Borrow “%1” on whose card?"] = "Lån “%1” på hvis kort?",
    ["All %1 e-book loans on this card are in use. One frees up when a loan ends or is returned."] =
        "Alle %1 e-bogslån på dette kort er i brug. Der bliver plads, når et lån udløber eller afleveres.",
    ["\n\nThis uses e-book loan %1 of %2."] = "\n\nDette bruger e-bogslån %1 af %2.",
    ["\n\nThis title is always available and does not count toward your loans."] =
        "\n\nDenne titel kan altid lånes og tæller ikke med i din lånekvote.",
    ["Borrow “%1”?%2"] = "Lån “%1”?%2",
    ["Could not borrow “%1”:\n%2"] = "Kunne ikke låne “%1”:\n%2",
    ["Borrowed “%1” until %2."] = "Du har lånt “%1” til %2.",
    ["Reading Biblo books in KOReader isn't available yet.\n\nBiblo sends books encrypted for its own app, and this plugin can't open them. Your loan is safe: read it in the Biblo app until it ends."] =
        "Du kan ikke læse Biblo-bøger i KOReader endnu.\n\nBiblo sender bøgerne krypteret til sin egen app, og dette plugin kan ikke åbne dem. Dit lån er i orden: læs det i Biblo-appen, til det udløber.",
    ["Return “%1” now?\n\nIt frees up the loan straight away."] = "Aflever “%1” nu?\n\nLånet bliver frigivet med det samme.",
    ["Returned “%1”."] = "Du har afleveret “%1”.",
    ["Could not renew:\n%1"] = "Kunne ikke forny:\n%1",
    ["Renewed “%1” until %2."] = "Du har fornyet “%1” til %2.",
    ["Renewed %1 loans."] = "Du har fornyet %1 lån.",
    ["Borrow “%1” now? Your reservation becomes a loan."] = "Lån “%1” nu? Din reservering bliver til et lån.",
    ["Could not borrow it:\n%1"] = "Lånet kunne ikke gennemføres:\n%1",
    ["Reserve “%1” on whose card?"] = "Reservér “%1” på hvis kort?",
    ["Could not reserve “%1”:\n%2"] = "Kunne ikke reservere “%1”:\n%2",
    ["Reserved “%1”. You'll get it when a copy is free."] = "Du har reserveret “%1”. Du får besked, når den er klar.",
    ["Could not load the cover:\n%1"] = "Kunne ikke hente forsiden:\n%1",
    ["Nothing here"] = "Her er intet",
    ["More by %1"] = "Mere af %1",
    ["The series: %1"] = "Serien: %1",
    ["Readers also borrowed"] = "Andre lånte også",
    ["Not offered in your municipality"] = "Ikke tilgængelig i din kommune",
    ["Your library doesn't lend this title through Biblo."] = "Dit bibliotek udlåner ikke denne titel gennem Biblo.",
    ["1 day left. "] = "1 dag tilbage. ",
    ["%1 days left. "] = "%1 dage tilbage. ",
    ["On loan to %1 until %2"] = "Lånt af %1 til %2",
    ["On loan until %1"] = "Lånt af dig · udløber %1",
    ["Read it in the Biblo app for now."] = "Læs den i Biblo-appen indtil videre.",
    ["Borrow it by %1, or it goes to the next in the queue."] = "Lån den senest %1, ellers går den videre til den næste i køen.",
    ["Borrow it before the reservation runs out."] = "Lån den, før reserveringen udløber.",
    ["Reserved · ready to borrow"] = "Reserveret · klar til lån",
    ["Expected around %1."] = "Kan lånes om ca. %1.",
    ["You'll get it when a copy is free."] = "Du får besked, når den er klar.",
    ["Reserved by %1"] = "Reserveret af %1",
    ["Reserved"] = "Reserveret af dig",
    ["Audiobook only"] = "Kun som lydbog",
    ["Biblo has no e-book edition of this title."] = "Biblo har ingen e-bogsudgave af denne titel.",
    ["Podcast"] = "Podcast",
    ["Not available as an e-book"] = "Findes ikke som e-bog",
    ["Available to borrow"] = "Kan lånes",
    ["Borrowing from KOReader isn't available yet. Borrow it in the Biblo app."] =
        "Du kan ikke låne fra KOReader endnu. Lån den i Biblo-appen.",
    ["Always available: doesn't count toward your loans."] = "Kan altid lånes: tæller ikke med i din lånekvote.",
    ["Uses one of your e-book loans."] = "Bruger et af dine e-bogslån.",
    ["All copies are out"] = "Alle eksemplarer er udlånt",
    ["Reserve it and borrow it when it's your turn."] = "Reservér den, og lån den, når det er din tur.",
    ["Not available right now"] = "Ikke tilgængelig lige nu",
    ["Could not open “%1”:\n%2"] = "Kunne ikke åbne “%1”:\n%2",
    ["Classification %1"] = "Emnetal %1",
    ["%1, book %2"] = "%1, bind %2",
    ["On your list"] = "På huskelisten",
    ["Added to your want-to-read list."] = "Føjet til din huskeliste",
    ["Read"] = "Læs",
    ["Renew loan"] = "Forny lån",
    ["Cancel reservation"] = "Slet reservering",
    ["Cancel your reservation of “%1”? It goes to the next in the queue."] =
        "Slet din reservering af “%1”? Den går videre til den næste i køen.",
    ["Cancel your reservation of “%1”?"] = "Slet din reservering af “%1”? Du mister din plads i køen.",
    ["Reserve"] = "Reservér",
    ["Read a sample"] = "Prøv",
    ["Editions (%1)"] = "Udgaver (%1)",
    ["View cover full size"] = "Se forsiden i fuld størrelse",
    ["Subjects: %1"] = "Emner: %1",
    [ [[You can borrow up to %1 e-books and %2 audiobooks at a time.

A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.

Some titles are always available ("Bøger, du altid kan låne"). They don't count toward your loans, but you can have at most %4 of them at once.

If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.]] ] =
        [[Du kan låne op til %1 e-bøger og %2 lydbøger ad gangen.

Et lån varer %3 dage og udløber automatisk: du skal ikke aflevere noget. Når lånet udløber, er pladsen fri igen.

Nogle bøger er markeret som "Bøger, du altid kan låne". De tæller ikke med i din lånekvote, men du kan højst låne %4 af dem ad gangen.

Er alle eksemplarer udlånt, kan du reservere bogen. Når det er din tur, er den klar til lån i nogle dage.]],
    ["No cover"] = "Ingen forside",
    ["New search"] = "Ny søgning",
    ["E-books only"] = "Kun e-bøger",
    ["On"] = "Til",
    ["Off"] = "Fra",
    ["Browse categories"] = "Gå på opdagelse",
    ["Recent searches"] = "Seneste søgninger",
    ["More about this book"] = "Mere om bogen",
    ["Clear"] = "Nulstil",
    ["Age"] = "Alder",
    ["Read it in the Biblo app for now."] = "Læs den i Biblo-appen indtil videre.",
    ["Doesn't count toward your loans"] = "Tæller ikke med i dine lån",
    ["Uses one of your e-book loans"] = "Bruger et af dine e-bogslån",
    ["Expires %1"] = "Udløber %1",
    ["On loan to %1"] = "Lånt af %1",
    ["On loan"] = "Lånt af dig",
    ["Reserve it and wait your turn"] = "Reservér den, og vent på din tur",
    ["Read a sample"] = "Prøv",
    ["Series"] = "Serie",
    ["Clear filters"] = "Nulstil",
    ["Show results"] = "Vis resultater",
    ["%1 chosen ›"] = "%1 valgt ›",
    ["Filters"] = "Tilpas",
    ["Type something to get suggestions for."] = "Skriv noget for at få søgeforslag.",
    ["No suggestions"] = "Ingen søgeforslag",
    ["Suggestions for “%1”"] = "Søgeforslag til “%1”",
    ["No results"] = "Ingen resultater",
    ["Could not load the categories:\n%1"] = "Kunne ikke hente kategorierne:\n%1",
    ["Categories"] = "Kategorier",
    ["Nothing in this category yet"] = "Der er intet i denne kategori endnu",
    ["Search Biblo"] = "Søg i Biblo",
    ["Title, author or subject"] = "Titel, forfatter eller emne",
    ["e-books only"] = "kun e-bøger",
    ["%1 more"] = "%1 mere",
    ["Filters: %1 ›"] = "Tilpas: %1 ›",
    ["Filters ›"] = "Tilpas ›",
    ["Show more (%1 of %2)"] = "Vis flere (%1 af %2)",
    ["%1 · %2 results"] = "%1 · %2 resultater",
    ["E-book"] = "E-bog",
    ["Audiobook"] = "Lydbog",
    -- Language setting and error messages (added with this module).
    ["Language"] = "Sprog",
    ["Automatic"] = "Automatisk",
    ["Automatic (%1)"] = "Automatisk (%1)",
    ["Language: %1"] = "Sprog: %1",
    ["Wrong card number or PIN."] = "Forkert lånernummer eller pinkode.",
    ["No connection to the library. Check the Wi-Fi and try again."] =
        "Ingen forbindelse til biblioteket. Tjek wifi, og prøv igen.",
    ["Your session has ended. Sign in again on the Account tab."] = "Du er blevet logget ud. Log ind igen under Konto.",
    ["This isn't available from KOReader yet. Use the Biblo app for it."] =
        "Det kan du ikke endnu fra KOReader. Brug Biblo-appen til det.",
    ["Your loan quota is used up. One frees up when a loan ends."] =
        "Din lånekvote er opbrugt. Der bliver plads, når et lån udløber.",
    ["You already have this on loan."] = "Du har allerede lånt denne.",
    ["You have already reserved this."] = "Du har allerede reserveret denne.",
    ["The library couldn't find it."] = "Biblioteket kunne ikke finde den.",
    ["That isn't in the offline sample data."] = "Det findes ikke i de gemte prøvedata.",
    ["The library didn't accept that. Check what you entered."] = "Biblioteket godtog det ikke. Tjek det, du har skrevet.",
    ["This loan can't be renewed."] = "Dette materiale kan ikke fornys",
    ["It's available now. Borrow it instead."] = "Den kan lånes nu. Lån den i stedet.",
    ["The loan ends by itself. Read it in the Biblo app for now."] =
        "Lånet udløber af sig selv. Læs den i Biblo-appen indtil videre.",
    ["Choose your library first."] = "Du skal vælge et bibliotek.",
    ["Signing in failed. Try again in a moment."] = "Login mislykkedes. Prøv igen om lidt.",
    ["Your library doesn't allow this."] = "Dit bibliotek tillader det ikke.",
    ["The library's service has a problem. Try again later."] = "Bibliotekets tjeneste har problemer. Prøv igen senere.",
    -- The custom-painted screens (bibloapp.lua, biblokit.lua).
    ["No loans right now.\nBorrow a book from Home or Search."] = "Du har ingen lån lige nu.\nLån en bog fra Forside eller Søg.",
    ["No reservations.\nReserve a book that's out, and borrow it when it's your turn."] =
        "Du har ingen reserveringer.\nReservér en bog, der er udlånt, og lån den, når det er din tur.",
    ["Page %1 of %2"] = "Side %1 af %2",
    ["See all (%1)"] = "Se alle (%1)",
    ["Nothing here."] = "Her er ikke noget.",
    ["✓ E-books only"] = "✓ Kun e-bøger",
    ["Filters (%1)"] = "Tilpas (%1)",
    ["Search first, then narrow the results."] = "Søg først, og tilpas så resultaterne.",
    ["%1 result"] = "%1 resultat",
    ["%1 results"] = "%1 resultater",
    ["Searching…"] = "Søger…",
    ["Search the library by title, author or subject."] = "Søg i biblioteket efter titel, forfatter eller emne.",
    ["Nothing found for “%1”."] = "Vi fandt ingen resultater for “%1”.",
    ["Only titles that are always available"] = "Kun titler, der altid kan lånes",
    ["%1 of %2 loans used"] = "%1 af %2 lån brugt",
    ["OK"] = "OK",
    ["%1 ahead of you in the queue."] = "%1 foran dig i køen.",
    ["Subjects"] = "Emner",
    ["Sample"] = "Prøv",
    ["About this book"] = "Om bogen",
    ["Edition %1"] = "Udgave %1",
    ["%1 borrowed"] = "%1 lånt",
    ["%1 left of %2"] = "%1 tilbage af %2",
    ["My Loans"] = "Lån",
    ["Loans (%1)"] = "Lån (%1)",
    ["Reservations (%1)"] = "Reserveringer (%1)",
    ["Unpaid fees: %1"] = "Udestående betaling: %1",
    ["Pay at your library or in the Biblo app."] = "Betal på dit bibliotek eller i Biblo-appen.",
    ["Renew all"] = "Forny alle",
    ["Borrow by %1"] = "Lån senest %1",
    ["%1 ahead of you in the queue"] = "%1 foran dig i køen",
    ["Expected around %1"] = "Forventet omkring %1",
    ["In the queue"] = "I kø",
    ["Your card number and PIN go only to your library's login. The PIN is never stored."] = "Dit lånernummer og din pinkode sendes kun til bibliotekernes login. Pinkoden gemmes aldrig.",
    ["Active"] = "Aktiv",
    ["Library card"] = "Lånerkort",
    ["Name"] = "Navn",
    ["E-book loans"] = "E-bogslån",
    ["Audiobook loans"] = "Lydbogslån",
    ["More"] = "Mere",
    ["Today"] = "I dag",
    ["Message"] = "Besked",
    ["Delete message"] = "Slet besked",
    ["Delete this message?"] = "Slet beskeden?",
    ["It's removed from your messages on every device."] = "Den slettes fra dine beskeder på alle enheder.",
    ["Change library?"] = "Skift bibliotek?",
    ["Email reminders"] = "Påmindelser på mail",
    ["When a reservation is ready or a loan is ending"] = "Når en reservering er klar, eller et lån udløber",
    ["SMS reminders"] = "Påmindelser på sms",
    ["Security"] = "Sikkerhed",
    ["About"] = "Om",
    ["Service status"] = "Driftsstatus",
    ["Home"] = "Forside",
    ["Children or adults"] = "For børn / voksne",
    ["Author"] = "Forfatter",
    ["Subject"] = "Emne",
    ["Fiction or non-fiction"] = "Fiktion / nonfiktion",
    ["Genre"] = "Genre / form",
    ["Year published"] = "Udgivelsesår",
    ["Fiction"] = "Fiktion",
    ["Non-fiction"] = "Nonfiktion",
    ["For adults"] = "Til voksne",
    ["For children"] = "Til børn",
    ["Suggestions"] = "Søgeforslag",
    ["Sign in first"] = "Log ind først",
    ["This title is always available and does not count toward your loans."] = "Denne titel kan altid lånes og tæller ikke med i din lånekvote.",
    ["No loans left"] = "Ingen lån tilbage",
    ["This uses e-book loan %1 of %2."] = "Det bruger e-bogslån %1 af %2.",
    ["Borrow “%1”?"] = "Lån “%1”?",
    ["Keep it"] = "Behold",
    ["Your reservation becomes a loan."] = "Din reservering bliver til et lån.",
    ["Borrowed."] = "Lånt.",
    ["Return “%1” now?"] = "Aflever “%1” nu?",
    ["It frees up the loan straight away."] = "Så bliver lånet frigivet med det samme.",
    ["Sign in on the Account tab to see your loans."] = "Log ind under Konto for at se dine lån.",
    ["Ready to borrow (%1)"] = "Klar til lån (%1)",
    ["In queue (%1)"] = "I kø (%1)",
    ["Sign in with your library card to borrow e-books from Danish public libraries."] = "Log ind med dit lånerkort for at låne e-bøger fra de danske folkebiblioteker.",
    ["People on this device"] = "Personer på denne enhed",
    ["Switch ›"] = "Skift ›",
    ["Follows KOReader's language"] = "Følger KOReaders sprog",
    ["You won't get reminders there any more."] = "Du får ikke længere påmindelser der.",
    ["Support"] = "Support",
    ["Discover"] = "Opdag",
}

local DA_MONTHS = { "jan.", "feb.", "mar.", "apr.", "maj", "jun.", "jul.", "aug.", "sep.", "okt.", "nov.", "dec." }

local I18n = {}

--- "da" or "en".
function I18n.language()
    local env = os.getenv("BIBLO_LANG")
    if env == "da" or env == "en" then return env end
    local choice = G_reader_settings and G_reader_settings:readSetting(SETTING) or "auto"
    if choice == "da" or choice == "en" then return choice end
    local ui = G_reader_settings and G_reader_settings:readSetting("language") or os.getenv("LANGUAGE") or ""
    return tostring(ui):sub(1, 2) == "da" and "da" or "en"
end

function I18n.setting() return G_reader_settings:readSetting(SETTING) or "auto" end
function I18n.setSetting(v) G_reader_settings:saveSetting(SETTING, v) end

--- "24 Nov" / "24. nov." (with_year: "24 Nov 2026" / "24. nov. 2026").
function I18n.date(timestamp, with_year)
    local t = os.date("*t", timestamp)
    if I18n.language() == "da" then
        local s = t.day .. ". " .. DA_MONTHS[t.month]
        return with_year and (s .. " " .. t.year) or s
    end
    local s = (os.date("%d %b", timestamp):gsub("^0", ""))
    return with_year and (s .. " " .. t.year) or s
end

setmetatable(I18n, {
    __call = function(_self, text)
        if I18n.language() == "da" then
            local t = da[text]
            if t then return t end
        end
        return gettext(text)
    end,
})

return I18n
