// Internal: the mock backend.
//
// Two halves:
//   * Snapshots: recorded responses of the anonymous (catalogue) endpoints,
//     one file per request under <mockDir>/api/. `biblo-cli --record` writes
//     them from the live API; mock="all" serves them back.
//   * Account: a fake signed-in patron whose loans, reservations and
//     favourites live in <stateDir>/mock-account.json, seeded from
//     <mockDir>/account.json. It answers in the API's own DTO shapes, so the
//     normalizers run exactly as they do against the real server.
#pragma once
#include <map>
#include <string>

#include "biblo/biblo.h"
#include "http.h"

namespace biblo::detail {

class Mock {
public:
    Mock(std::string mockDir, std::string stateDir);

    // Snapshot lookup; false when no recording exists for this request.
    bool serve(const HttpRequest& req, HttpResponse& resp) const;
    void record(const HttpRequest& req, const HttpResponse& resp) const;
    static std::string fileName(const HttpRequest& req);

    // Account state, persisted after each change. use() picks which demo
    // patron the calls below act on; `seed` is the fixture it starts from.
    void use(const std::string& accountId, const std::string& seed);
    json& account();
    void save();
    void reset();

    const std::string& dir() const { return mockDir_; }

private:
    std::string mockDir_;
    std::string stateDir_;
    std::string accountId_;
    std::string seed_ = "account.json";
    json account_;
    bool loaded_ = false;
    std::map<std::string, json> memory_;  // other patrons' state when there is no stateDir
    std::string statePath() const;
};

std::string readFile(const std::string& path);   // "" when missing or unreadable
bool fileExists(const std::string& path);
// A server-supplied identifier as a file name: only [A-Za-z0-9._-], no
// leading dot, at most 100 characters; "" when nothing usable remains.
std::string safeFileName(const std::string& s);         // a non-empty regular file
// Creates the directory (and parents, 0700) and checks that it is a real
// directory owned by this user, not a symlink planted by someone else.
bool ensurePrivateDir(const std::string& path);
// Identity of a file's current version: changes when it is replaced or written.
struct FileStamp {
    long long mtimeNs = -1, size = -1, inode = -1;
    bool operator==(const FileStamp& o) const { return mtimeNs == o.mtimeNs && size == o.size && inode == o.inode; }
};
FileStamp fileStamp(const std::string& path);    // all -1 when missing

// An exclusive flock(2) on `path` (created 0600) for the object's lifetime;
// a no-op for an empty path. Serialises read-modify-write of shared state
// between processes using the same state directory.
class FileLock {
public:
    explicit FileLock(const std::string& path);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
private:
    int fd_ = -1;
};

// Write via a unique temporary file and rename(2), so readers never see a
// partial file. privateMode: 0600 from creation on; otherwise 0666 & ~umask.
bool writeFileAtomic(const std::string& path, const std::string& data, bool privateMode = false);

}  // namespace biblo::detail
