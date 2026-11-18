// Data layer of the Kindle app: a thin layer over libbiblo that turns its
// normalized JSON into the structs the screens draw, plus the cover cache.
// No GTK in here, so the same code runs on the Kindle and in the preview.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace biblo { class Client; }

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
    // Title page state.
    std::string availability;  // "available", "reservable", "unavailable", "" (unknown)
    bool favorite = false;
    // Loans and reservations.
    std::string loanId;
    int64_t loanDate = 0;
    int64_t expires = 0;     // loan due date, unix seconds
    std::string reservationId;
    int64_t expectedDate = 0;
    // Whose loan or reservation it is, on a device several people use.
    std::string ownerId, ownerName;
};

struct Person {
    std::string id, name, card;
    bool active = false;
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
};

struct Library {
    std::string id, name, city;
};

class Core {
public:
    // mock: "", "account" or "all" (see libbiblo). mockDir: the fixtures.
    Core(std::string dataDir, std::string mock, std::string mockDir, std::string agency);
    ~Core();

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
    std::vector<Book> search(const std::string& query, int offset, int& total, std::string& err);
    std::optional<Book> work(const std::string& id, std::string& err);
    std::vector<Book> related(const std::string& url, std::string& err);

    // Everyone's, each tagged with its owner.
    std::vector<Book> loans(std::string& err);
    std::vector<Book> reservations(std::string& err);
    AccountInfo account(std::string& err, const std::string& accountId = "");
    // accountId "" = the active person.
    bool borrow(const std::string& id, const std::string& accountId, std::string& err);
    bool reserve(const std::string& id, const std::string& accountId, std::string& err);
    bool returnLoan(const std::string& loanId, const std::string& accountId, std::string& err);
    bool setFavorite(const std::string& id, bool on, std::string& err);

    // Local file path of a cover, downloading it on first use. "" on failure.
    std::string coverPath(const Book& b);

    const std::string& dataDir() const { return dataDir_; }
    bool mocked() const { return !mock_.empty(); }

private:
    std::string dataDir_;
    std::string mock_;
    std::unique_ptr<biblo::Client> client_;
    mutable std::mutex mutex_;  // one request at a time through the client
    bool fetchFile(const std::string& url, const std::string& path);
};

std::string formatDate(int64_t unixSeconds);   // "24 Aug 2026"
int daysLeft(int64_t unixSeconds);
