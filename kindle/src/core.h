// Data layer: everything that talks to eReolen, the shared.json browse blob,
// the cover cache and the session file. No GTK in here, so the same code runs
// on the Kindle and in the desktop preview.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

struct Book {
    std::string id;          // eReolen identifier, e.g. 870970-basis:52519365
    std::string title;
    std::string author;
    std::string year;
    std::string publisher;
    std::string description;
    std::string recordType;  // "ebook", "audiobook", ...
    std::string format;      // e.g. "epub", "epub-fixed"
    std::string coverUrl;
    std::vector<std::string> subjects;
    int64_t expires = 0;     // loans only: unix seconds
    std::string loanStatus;  // getLoanStatuses value, title page only
    bool blue = false;       // "Bøger, du altid kan låne": does not count toward the quota
};

struct Shelf {
    std::string title;
    std::vector<Book> items;
};

struct AccountInfo {
    std::string libraryName;
    std::string cardMasked;
    int loans = 0;
    int maxLoans = 0;
    int maxReservations = 0;
    int reservations = 0;
    int wantToRead = 0;
};

class Core {
public:
    explicit Core(std::string dataDir);

    // Session. login() keeps the token in <dataDir>/session.json (mode 0600).
    bool restoreSession();
    bool login(const std::string& card, const std::string& pin,
               const std::string& libraryCode, std::string& err);
    void logout();
    bool loggedIn() const { return loggedIn_; }

    std::vector<Book> loans(std::string& err);
    std::vector<Book> search(const std::string& query, int offset, int& total, std::string& err);
    std::optional<Book> product(const std::string& id, std::string& err);
    std::vector<Shelf> frontPage(std::string& err);
    AccountInfo account(std::string& err);

    // Borrow (createLoan). Costs a quota slot unless the title is blue, and
    // cannot be undone: eReolen has no early return.
    bool borrow(const std::string& id, std::string& err);
    bool isBlue(const std::string& id);
    std::map<std::string, std::string> loanStatuses(const std::vector<std::string>& ids);
    std::vector<Book> blueEbooks(const std::string& query, std::string& err);

    // Fulfilment ticket (.acsm) for an active loan. Returns the file path.
    std::string downloadTicket(const std::string& id, std::string& err);

    // Local file path of a cover, downloading it on first use. "" on failure.
    std::string coverPath(const Book& b);

    const std::string& dataDir() const { return dataDir_; }

private:
    std::string dataDir_;
    bool loggedIn_ = false;
    std::string card_;
    std::string libraryCode_;
    struct TokenData { int64_t timeFetched = 0; std::string sessid, expirationDate; int library = 0; } tok_;
    void saveSession();
    bool fetchFile(const std::string& url, const std::string& path);
};

std::string formatDate(int64_t unixSeconds);   // "24 Aug 2026"
int daysLeft(int64_t unixSeconds);
std::string libraryDisplayName(const std::string& code);  // "odensebib" -> "Odense"
