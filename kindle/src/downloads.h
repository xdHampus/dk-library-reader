// Downloaded files: the list libbiblo keeps (`downloads`), the state of one
// download as the screens show it, and saving and removing samples. No GTK
// in here; the functions that take a Core run on a worker (see async.h).
//
// Nothing assumes that a download is a sample: a Download carries its
// `kind`, and the state, progress and remove UI work per (kind, work id).
// Samples are the only kind the app downloads today.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "biblo/biblo.h"

class Core;

// A file saved on this device, as `downloads` lists it.
struct Download {
    std::string kind;   // "sample"
    std::string id;     // work id
    std::string format, title, creator;
    std::string path;   // libbiblo's file; the key for delete_download
    int64_t size = 0, savedAt = 0;
};

// One work's download of one kind, as the title page shows it.
struct DownloadState {
    enum Phase { Idle, Downloading, Done, Failed };
    Phase phase = Idle;
    double fraction = -1;   // Downloading: 0..1, or -1 while the size is unknown
    unsigned gen = 0;       // the download in flight; older progress is dropped
    std::shared_ptr<std::atomic<bool>> cancel;  // Downloading: set to stop it
    Download file;          // Done: what was saved
    std::string copy;       // Done: the copy in the documents folder
    std::string error;      // Failed
};

// The key of a work's download of one kind in App::downloads.
std::string downloadKey(const std::string& kind, const std::string& workId);
std::vector<Download> toDownloads(const biblo::json& list);

// done/total as 0..1; -1 when the total is unknown (total <= 0).
double progressFraction(int64_t done, int64_t total);
// "60%" / "60 %" (Danish), from a fraction; "" when it is unknown.
std::string percentText(double fraction);
// "1.2 MB", "840 KB" / "1,2 MB" in Danish.
std::string formatSize(int64_t bytes);
// "Sample", translated; another kind as libbiblo names it.
std::string kindName(const std::string& kind);

// Thins progress callbacks before they go to the main loop (and to the
// e-ink screen): the first, then one every `minMs` that moved by at least
// `minStep` (any time for an unknown total), and always the last.
class ProgressThrottle {
public:
    explicit ProgressThrottle(double minStep = 0.05, int64_t minMs = 250) : minStep_(minStep), minMs_(minMs) {}
    bool due(int64_t done, int64_t total, int64_t nowMs);

private:
    double minStep_;
    int64_t minMs_;
    double last_ = -2;
    int64_t lastMs_ = 0;
    bool first_ = true;
};

// The documents folder: $BIBLO_DOCUMENTS, else <dataDir>/documents.
std::string documentsDir(const std::string& dataDir);
// The copies the app put in the documents folder for a download, whether or
// not they exist. Samples: "Sample - <title>.epub" and its .azw3.
// Another kind adds its own names here.
std::vector<std::string> documentCopies(const Download& d, const std::string& docsDir);

// --- worker side (calls Core) ---

// The state of a work's `kind` download from what is on disk: Done when
// libbiblo lists it and its copy is in the documents folder, else Idle.
DownloadState downloadOnDisk(Core& core, const std::string& kind, const std::string& workId, const std::string& docsDir);
std::vector<Download> listDownloads(Core& core, std::string& err);

// Downloads a title's sample (reporting to `progress`, which returns false
// to cancel), converts it with `convert` ($BIBLO_CONVERT, may be empty) and
// puts it in `docsDir`. On failure, err is set; `code` is libbiblo's code
// ("cancelled" when stopped).
struct SavedSample {
    Download file;
    std::string copy;  // .azw3 when converted, else .epub
};
SavedSample saveSample(Core& core, const std::string& workId, const std::string& title, const std::string& docsDir,
                       const std::string& convert, biblo::Client::Progress progress, std::string& err, std::string& code);

// Deletes the file libbiblo saved and the app's copies of it.
bool removeDownload(Core& core, const Download& d, const std::string& docsDir, std::string& err);
