// Data layer of the Kindle app: a thin layer over libbiblo that turns its
// normalized JSON into the structs the screens draw, plus the cover cache.
// No GTK in here, so the same code runs on the Kindle and in the preview.
//
// Threading: biblo::Client is not thread-safe, so every Core method that
// reaches the client holds one mutex for the whole network round trip. A
// call can therefore block for as long as the slowest request in flight;
// the GTK main thread must not call Core (see async.h).
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "biblo/biblo.h"

struct Related {
    std::string type;   // AUTHOR, SERIES, RECOMMENDATION, ...
    std::string title;
    std::string url;
};

struct Book {
    std::string id;          // Biblo work id, e.g. work-of:870970-basis:07813414
    std::string title;
    std::string author;
    std::string year;
    std::string publisher;
    std::string description;
    std::string format;      // "ebook", "audiobook", "podcast", "other"
    std::string coverUrl;
    std::string series;      // "Title" or "Title, 3"
    std::vector<std::string> formats;
    std::vector<std::string> subjects;
    std::vector<Related> related;
    bool blue = false;       // always loanable: outside the loan quota
    // An eReolen Global title: its e-book is lent and read in OverDrive's
    // Libby app, not Biblo; this is its link there. Empty for Biblo's own.
    std::string onlineUrl, onlineSource;
    // Title page state.
    std::string availability;  // "available", "reservable", "unavailable", "" (unknown)
    bool favorite = false;
    // Loans and reservations.
    std::string loanId;
    std::string loanFormat;
    bool loanSaved = false, offlineLoan = false;
    int64_t loanDate = 0;
    int64_t expires = 0;     // loan due date, unix seconds
    std::string reservationId;
    int64_t expectedDate = 0;
    // Whose loan or reservation it is, on a device several people use.
    std::string ownerId, ownerName;
    bool renewable = false;    // a loan that can be renewed
    std::string status;        // reservation: "ready" (can be borrowed) or "waiting"
    int64_t readyUntil = 0;    // ready reservation: borrow by
    int queuePosition = 0;     // waiting reservation: place in the queue, 0 = unknown
    bool external = false;     // not offered in this municipality
    std::string shelfmark, audience, language, extent;
    biblo::json records = biblo::json::array();  // editions (normalized records)
};

struct Person {
    std::string id, name, card;
    bool active = false;
};

// A search suggestion while typing: "George Orwell", an author.
struct Suggestion {
    std::string label;  // what to show
    std::string kind;   // author, subject, title
    std::string query;  // the search it stands for
    std::string type;   // search type: creator, subject, title
};

struct Shelf {
    std::string title;
    std::vector<Book> items;
};

struct AccountInfo {
    std::string id;
    std::string name;
    std::string libraryName;
    std::string cardMasked;
    int loans = 0;
    int ebookLoansUsed = 0, ebookLoansMax = 0;
    int audioLoansUsed = 0, audioLoansMax = 0;
    int reservations = 0, maxReservations = 0;
    int wantToRead = 0;
    int loanDays = 30;
    int blueUsed = 0, blueMax = 30;
    bool hasEmail = false, emailNotify = false, hasPhone = false, phoneNotify = false;
    std::string email, phone;
    double feesOutstanding = 0;
    int unreadMessages = 0;
    int pinLength = 4;
};

struct Message {
    std::string id, title, body;
    int64_t created = 0;
    bool seen = false;
};

struct Library {
    std::string id, name, city;
};

class Core {
public:
    // mock: "", "account" or "all" (see libbiblo). mockDir: the fixtures.
    Core(std::string dataDir, std::string mock, std::string mockDir, std::string agency);
    ~Core();
    bool loanResource(const std::string& reader, const std::string& path,
                      std::string& bytes, std::string& mediaType);

    bool loggedIn() const;
    // Adds a person (or switches to them if already signed in).
    bool login(const std::string& card, const std::string& pin, std::string& err);
    void logout(const std::string& accountId = "");  // "" = the active person
    std::vector<Person> people();
    bool switchTo(const std::string& accountId, std::string& err);
    std::string agencyId() const;
    bool setLibrary(const std::string& id, std::string& err);
    std::vector<Library> libraries(std::string& err);

    std::vector<Shelf> frontPage(std::string& err);
    // The Home tabs: "always" (titles that never count toward loans), the
    // curated categories, and one category's shelves.
    std::vector<Shelf> alwaysAvailable(std::string& err);
    std::vector<std::pair<std::string, std::string>> categories(std::string& err);  // id, title
    std::vector<Shelf> category(const std::string& id, std::string& err);
    // filters: { <facet id>: [<value key>, ...] }, e.g. { materialTypesGeneral: ["e-bøger"] }.
    std::vector<Book> search(const std::string& query, int offset, int& total, std::string& err,
                             const biblo::json& filters = biblo::json::object(), const std::string& type = "");
    std::vector<Suggestion> suggest(const std::string& prefix);
    std::optional<Book> work(const std::string& id, std::string& err);
    std::vector<Book> related(const std::string& url, std::string& err);

    // Everyone's, each tagged with its owner.
    std::vector<Book> loans(std::string& err);
    std::vector<Book> reservations(std::string& err);
    AccountInfo account(std::string& err, const std::string& accountId = "");
    // accountId "" = the active person.
    bool borrow(const std::string& id, const std::string& accountId, std::string& err);
    bool reserve(const std::string& id, const std::string& accountId, std::string& err);
    bool setFavorite(const std::string& id, bool on, std::string& err);

    std::vector<Message> messages(std::string& err);

    // Any other libbiblo operation; returns its data, or null with err set
    // (translated) and, if asked, the library's error code.
    biblo::json call(const std::string& op, const biblo::json& args, std::string& err, std::string* code = nullptr);
    // The same, reporting download progress to `progress` (on this worker
    // thread, with Core's mutex held: it must not call Core) for this call only.
    biblo::json call(const std::string& op, const biblo::json& args, std::string& err, std::string* code,
                     biblo::Client::Progress progress);

    // Local file path of a cover, downloading it on first use. "" on failure.
    std::string coverPath(const Book& b);

    const std::string& dataDir() const { return dataDir_; }
    bool mocked() const { return !mock_.empty(); }
    // "", "account" or "all".
    const std::string& mockMode() const { return mock_; }

private:
    std::vector<Shelf> shelves(const std::string& op, const biblo::json& args, std::string& err);
    std::string dataDir_;
    std::string mock_;
    std::unique_ptr<biblo::Client> client_;
    mutable std::mutex mutex_;  // one request at a time through the client, held for its full round trip
    bool fetchFile(const std::string& url, const std::string& path);
};

std::string formatDate(int64_t unixSeconds);   // "24 Aug 2026" / "24. aug. 2026"
std::string formatDate(int64_t unixSeconds, int64_t now);
int daysLeft(int64_t unixSeconds);
int daysLeft(int64_t unixSeconds, int64_t now);

// libbiblo's normalized documents to structs; exposed for the tests.
namespace detail {
Book toBook(const biblo::json& work);
std::vector<Book> toBooks(const biblo::json& list);
// A shelves document: e-books only, shelves of fewer than three dropped.
std::vector<Shelf> toShelves(const biblo::json& data);
}  // namespace detail
