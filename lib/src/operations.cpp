// The operations' contracts: the single source for docs/operations.md
// (biblo-cli --markdown) and for Client::operations().
#include "biblo/biblo.h"

namespace biblo {

namespace {

// Arguments every patron operation also takes.
const char* kAccountArg = "account?: string (an id from `accounts`; default: the active account)";

}  // namespace

const std::vector<OperationInfo>& operationInfo() {
    static const std::vector<OperationInfo> ops = {
        // ---- session
        {"session", "session", "Who is signed in, and the library in use.", "none",
         "{ signedIn, agencyId, mock, canBorrow, canReturn, accounts: number, id?, name?, card? }",
         {}},
        {"accounts", "session", "Everyone signed in on this device; switching needs no PIN.", "none",
         "[ { id, name, card, agencyId, active } ]", {}},
        {"switch_account", "session", "Make another signed-in account the active one.", "id: string",
         "as `session`", {"not_found"}},
        {"set_agency", "session",
         "Choose the library to browse while signed out (signed in, the card's library is used).",
         "agency: string", "{ agencyId }", {"rejected"}},
        {"login", "session",
         "Sign in with card number (or CPR) and PIN. Live, this walks login.bib.dk's form; demo patrons accept "
         "any card and PIN. The same card again switches to its account.",
         "card: string; pin: string; agency?: string (default: the current library)", "as `session`",
         {"no_library", "rejected", "wrong_credentials", "login_failed", "network"}},
        {"login_url", "session", "The login.bib.dk URL for a front end that signs in in a browser.",
         "agency?: string", "{ url, redirectUri }", {"no_library"}},
        {"login_code", "session", "Finish a browser sign-in with the code from the redirect.",
         "code: string; agency?: string", "as `session`", {"rejected", "unauthorized"}},
        {"logout", "session", "Sign one account out (default: the active one); the next one left becomes active.",
         "account?: string", "as `session`", {}},

        // ---- catalogue (anonymous)
        {"agencies", "catalogue", "Every Biblo library, sorted by name.", "none", "[Agency]", {}},
        {"agency", "catalogue", "One library, with its loan period and logo when the library has them.",
         "agency?: string (default: the current library)", "Agency + { loanDays?, logo? }",
         {"no_library", "not_found"}},
        {"front_page", "catalogue", "The library's front page: editorial shelves.",
         "max?: int = 8 (shelves)", "Page", {"no_library", "not_found"}},
        {"always_loanable", "catalogue",
         "The always-available titles (\"blue\": no queue, outside the loan quota), as shelves.",
         "max?: int = 8", "Page", {"no_library", "not_found"}},
        {"page", "catalogue", "Any content page by its API URL (e.g. from a shelf link).",
         "url: string; max?: int = 8", "Page", {"not_found"}},
        {"categories", "catalogue", "The curated categories.", "none", "[ { id, title, icon? } ]", {"no_library"}},
        {"category", "catalogue", "One category's shelves.", "id: string; max?: int = 8",
         "{ title, shelves: [Shelf] }", {"no_library", "not_found"}},
        {"search", "catalogue", "Search the catalogue; offset 0 also records the query in recent_searches.",
         "query: string; offset?: int = 0; limit?: int = 20; type?: \"all\" | \"creator\" | \"subject\" | "
         "\"title\"; filters?: { <facet id>: [<value key>] } (from `facets`)",
         "SearchPage", {"no_library", "rejected"}},
        {"suggest", "catalogue", "Autocomplete for a partial query, with the search each suggestion runs.",
         "query: string", "[ { title, label, kind, query, type, url } ]  (kind: \"author\" | \"subject\" | ...)",
         {"no_library"}},
        {"facets", "catalogue", "The filters Biblo offers for a query.", "query: string",
         "[ { id, name, values: [ { key, term } ] } ]", {"no_library"}},
        {"recent_searches", "catalogue", "The last eight searches on this device (needs a stateDir).", "none",
         "[string]", {}},
        {"work", "catalogue",
         "Everything about one title. Signed in, also the loan and reservation of anyone on the device "
         "(tagged with `account`) and whether the active account has it on want-to-read.",
         "id: string (work id)", "Work (full)", {"no_library", "rejected", "not_found"}},
        {"related", "catalogue", "A related list from a Work's `related[].url` or a suggestion's `url`.",
         "url: string", "[Work]", {"not_found"}},
        {"sample", "catalogue",
         "Download a title's free sample (EPUB, or MP3 with format audiobook) into <stateDir>/samples, or a "
         "per-user cache directory without one, and list it in `downloads`. Reports progress through "
         "Client::setProgress. With mock = \"all\", a small offline EPUB stands in.",
         "id: string; format?: \"ebook\" | \"audiobook\" = \"ebook\"",
         "{ path, url, format, title, creator }",
         {"no_library", "not_found", "no_sample", "online_only", "offline", "cancelled"}},
        {"downloads", "catalogue",
         "Files saved on this device, newest first. `kind` is \"sample\"; callers should show other kinds "
         "the same way and not assume the list holds samples only. Entries whose file has gone are left out.",
         "id?: string (only this work's)", "[Download]", {}},
        {"prefetch", "catalogue",
         "Download files (cover images) in the background and return at once; ask again with the same list "
         "to learn what has landed. Each file is written whole or not at all. A failed one is reported, and "
         "not tried again for a minute; so is an entry without an https URL and an absolute path. Uses the network in every mock mode, like covers.",
         "files: [ { url: string (https), path: string (absolute) } ]",
         "{ done: [url] (on disk), pending: number, failed: [url], offline: bool (a failure never reached "
         "the server) }",
         {}},
        {"delete_download", "catalogue", "Delete a file listed by `downloads`.",
         "path: string (as `downloads` gave it)", "{}", {"not_found"}},

        // ---- protected reading
        {"read_loan", "reader", "Open a protected EPUB for an active loan with a provider checkout.",
         "loanId: string; account?: string", "{ reader, sections, until, title, packagePath }",
         {"unauthorized", "not_found", "offline", "unsupported", "reader_setup", "reader_auth",
          "reader_permission", "reader_checkout", "reader_expired", "reader_download", "reader_key",
          "reader_format", "reader_recheck"}},
        {"download_loan", "reader", "Download and save an active e-book loan in the account's encrypted offline store.",
         "loanId: string; account?: string", "{ saved }",
         {"not_found", "reader_setup", "reader_offline_save", "reader_expired", "reader_download", "cancelled"}},
        {"delete_offline_loan", "reader", "Delete the saved copy of one loan from this device.",
         "loanId: string; account?: string", "{}", {"not_found", "reader_setup", "reader_offline_save"}},
        {"offline_loan_available", "reader", "Report whether the active account has a saved offline book.",
         "none", "{ available }", {}},
        {"save_offline_loan", "reader", "Save the open loan and its key in the account's encrypted offline cache.",
         "reader: string", "{}", {"reader_setup", "reader_expired", "reader_offline_save"}},
        {"open_offline_loan", "reader", "Open a saved loan. Recheck with Biblo if the last confirmed expiry passed.",
         "loanId?: string; account?: string; recheck?: boolean", "{ reader, sections, until, title, packagePath }",
         {"not_found", "unauthorized", "reader_setup", "reader_recheck", "reader_offline_key", "reader_expired",
          "reader_format", "reader_offline_save"}},
        {"loan_reader_status", "reader", "Check that a protected reading session is still active.",
         "reader: string", "{}", {"reader_expired"}},
        {"loan_reader_section", "reader", "Read one zero-based text section from the active protected loan.",
         "reader: string; section: integer", "{ text }", {"reader_expired", "reader_format"}},
        {"close_loan_reader", "reader", "Close the protected reading session and clear its content key from memory.",
         "reader: string", "{}", {}},

        // ---- patron
        {"account", "patron", "The card: counts, quotas, contact details, fees and unread messages.", kAccountArg,
         "Account", {"unauthorized"}},
        {"loans", "patron",
         "Current loans, soonest due first. Saved loans have `saved` set and are available offline. Without `account`: everyone's, each tagged with `account`; if some "
         "accounts fail, the rest are returned with code \"partial\".",
         kAccountArg, "[Loan]", {"unauthorized", "partial"}},
        {"reservations", "patron", "Reservations; without `account`, everyone's (as for `loans`).", kAccountArg,
         "[Reservation]", {"unauthorized", "partial"}},
        {"favorites", "patron", "The want-to-read list.", kAccountArg, "[Work]", {"unauthorized"}},
        {"borrow", "patron", "Borrow a title's e-book (or audiobook). Live, this creates a real loan.",
         std::string("id: string (work id); format?: \"ebook\" | \"audiobook\"; ") + kAccountArg, "Loan",
         {"unauthorized", "not_found", "already_loaned", "quota"}},
        {"return", "patron", "Return a loan early. Biblo has no early return; only demo patrons can.",
         std::string("loanId: string; ") + kAccountArg, "{}", {"unauthorized", "unsupported", "not_found"}},
        {"reserve", "patron", "Join the queue for a title whose copies are all out.",
         std::string("id: string; format?: \"ebook\" | \"audiobook\"; ") + kAccountArg,
         "Reservation ({} if the server returns none)",
         {"unauthorized", "not_found", "available", "already_reserved"}},
        {"cancel_reservation", "patron", "Leave a queue.", std::string("reservationId: string; ") + kAccountArg,
         "{}", {"unauthorized", "not_found"}},
        {"convert_reservation", "patron", "Borrow a reservation that is ready.",
         std::string("reservationId: string; claimId?: string (default: looked up); ") + kAccountArg,
         "live: { reservationId }; demo: Loan", {"unauthorized", "rejected", "not_found", "quota"}},
        {"renew", "patron", "Renew loans; all or nothing.",
         std::string("loanIds?: [string]; loanId?: string (at least one); ") + kAccountArg,
         "[Loan] with the new due dates", {"unauthorized", "rejected", "not_found", "not_renewable"}},
        {"favorite", "patron", "Put a title on the want-to-read list, or take it off.",
         std::string("id: string; on?: bool = true; ") + kAccountArg, "{}", {"unauthorized"}},
        {"update_contact", "patron",
         "Change the email address or phone number and whether reminders go to it. An empty string removes it.",
         std::string("email?: string; emailNotify?: bool; phone?: string; phoneNotify?: bool; ") + kAccountArg,
         "Account", {"unauthorized", "rejected"}},
        {"change_pin", "patron", "Change the library PIN (digits only).",
         std::string("old: string; new: string; ") + kAccountArg, "{}",
         {"unauthorized", "rejected", "wrong_credentials"}},
        {"messages", "patron", "The library's messages, newest first.", kAccountArg,
         "[ { id, title, body, created, seen, contentPath } ]", {"unauthorized"}},
        {"message_seen", "patron", "Mark a message as read.", std::string("id: string; ") + kAccountArg, "{}",
         {"unauthorized"}},
        {"delete_messages", "patron", "Delete messages.", std::string("ids: [string]; ") + kAccountArg, "{}",
         {"unauthorized"}},
        {"fees", "patron", "Unpaid fees (amounts in DKK).", kAccountArg,
         "[ { id, amount, reason, created, due? } ]", {"unauthorized"}},

        // ---- other
        {"help", "other", "Where to get help with Biblo.", "none", "{ title, text, url, status }", {}},
        {"mock_reset", "other", "Demo mode: put the demo patron back to its fixture.", kAccountArg, "{}", {}},
    };
    return ops;
}

const std::vector<ErrorCodeInfo>& errorCodes() {
    static const std::vector<ErrorCodeInfo> codes = {
        {"unauthorized", "Nobody is signed in, or the session expired and that account was signed out (HTTP 401)."},
        {"forbidden", "The library refused the request (HTTP 403)."},
        {"not_found", "No such title, loan, reservation, account, page or category (HTTP 404)."},
        {"rejected", "Missing or invalid arguments, or the library rejected them (HTTP 400/422)."},
        {"server", "The library answered with another error, or with something unreadable (HTTP 5xx, bad JSON)."},
        {"network", "The request never completed: no connection, DNS, TLS, timeout (status 0)."},
        {"offline", "mock = \"all\": the request is not in the offline data, or needs the network."},
        {"no_library", "No library chosen: pass one, call set_agency, or set Config::agencyId."},
        {"wrong_credentials", "Wrong card number or PIN (login, change_pin)."},
        {"login_failed", "login.bib.dk showed a page the sign-in walk does not recognise."},
        {"already_loaned", "The title is already on loan in that format."},
        {"already_reserved", "The title is already reserved."},
        {"available", "reserve: the title can be borrowed now, so there is nothing to reserve."},
        {"quota", "No loans (or always-available loans) left on the card."},
        {"not_renewable", "renew: a loan cannot be renewed (nothing was renewed)."},
        {"unsupported", "Not possible with Biblo (an early return)."},
        {"no_sample", "sample: the title has no sample."},
        {"online_only", "The e-book is offered only on the web (eReolen Global, read in Libby): see Work.online."},
        {"partial", "Not an error: ok is true, but some accounts' items are missing; `error` says whose and why."},
        {"cancelled", "A download was stopped by the progress callback (Client::setProgress)."},
        {"reader_setup", "Protected reading or offline storage is unavailable or has not been configured."},
        {"reader_auth", "The reader service could not authorize or verify the loan."},
        {"reader_permission", "The reader service denied access to the checkout."},
        {"reader_checkout", "The provider has no checkout for this loan."},
        {"reader_expired", "The protected reading session has ended."},
        {"reader_download", "The reader service did not provide a usable e-book download."},
        {"reader_key", "The protected e-book key could not be set up or unlocked."},
        {"reader_format", "The requested EPUB or section could not be read."},
        {"reader_recheck", "The loan status needs to be confirmed with Biblo."},
        {"reader_offline_key", "The saved offline loan could not be unlocked."},
        {"reader_offline_save", "The app could not store or update the offline loan."},
        {"unknown_operation", "No operation by that name."},
        {"internal", "A bug in libbiblo (an exception escaped an operation). Please report it."},
    };
    return codes;
}

}  // namespace biblo
