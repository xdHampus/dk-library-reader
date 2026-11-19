// Downloads: getting a sample with its progress on the button, removing a
// download, and Settings > Downloads. The state lives in A.downloads (see
// downloads.h); the title page draws from it.
#include <glib.h>

#include <algorithm>

#include "app.h"
#include "draw.h"
#include "i18n.h"
#include "rows.h"
#include "screens.h"

static std::string docsDir() { return documentsDir(A.core->dataDir()); }

// The download is the one the open title page shows.
static bool onScreen(const std::string& key) {
    return A.screen == Screen::Title && key == downloadKey("sample", A.title.id);
}

void refreshDownload(const std::string& kind, const std::string& workId) {
    std::string docs = docsDir(), key = downloadKey(kind, workId);
    async<DownloadState>([kind, workId, docs](std::string&) { return downloadOnDisk(*A.core, kind, workId, docs); },
        [key](DownloadState st, std::string) {
            auto it = A.downloads.find(key);
            // A download started meanwhile knows better.
            if (it != A.downloads.end() && it->second.phase == DownloadState::Downloading) return;
            if (st.phase == DownloadState::Idle) {
                // Keep a failure's message until the next try.
                if (it != A.downloads.end() && it->second.phase == DownloadState::Done) A.downloads.erase(it);
            } else {
                A.downloads[key] = st;
            }
            if (onScreen(key)) redraw();
        });
}

// Download the free sample (a plain EPUB), make it Kindle-readable with
// $BIBLO_CONVERT if there is one, and put it in the documents folder.
// Progress fills the sample button; a tap on it while it runs cancels.
void getSample(const Book& b) {
    std::string key = downloadKey("sample", b.id);
    DownloadState& st = A.downloads[key];
    if (st.phase == DownloadState::Downloading) {
        if (st.cancel) st.cancel->store(true);
        return;
    }
    st = DownloadState();
    st.phase = DownloadState::Downloading;
    st.fraction = 0;
    st.gen = ++A.downloadGen;
    st.cancel = std::make_shared<std::atomic<bool>>(false);
    if (A.screen == Screen::Title) A.status.clear();
    redraw();
    unsigned gen = st.gen;
    auto cancel = st.cancel;
    std::string id = b.id, title = b.title, docs = docsDir();
    const char* convEnv = getenv("BIBLO_CONVERT");
    std::string conv = convEnv ? convEnv : "";
    struct Out { SavedSample saved; std::string code; };
    async<Out>([=](std::string& err) {
        // On this worker, inside Core's call: only post to the main loop.
        auto throttle = std::make_shared<ProgressThrottle>();
        auto progress = [key, gen, cancel, throttle](int64_t done, int64_t total) {
            if (throttle->due(done, total, g_get_monotonic_time() / 1000)) {
                double f = progressFraction(done, total);
                bg::onMain([key, gen, f]() {
                    auto it = A.downloads.find(key);
                    if (it == A.downloads.end() || it->second.gen != gen || it->second.phase != DownloadState::Downloading) return;
                    it->second.fraction = f;
                    if (onScreen(key)) redraw();
                });
            }
            return !cancel->load();
        };
        Out o;
        o.saved = saveSample(*A.core, id, title, docs, conv, progress, err, o.code);
        return o;
    }, [key, gen](Out o, std::string err) {
        auto it = A.downloads.find(key);
        if (it == A.downloads.end() || it->second.gen != gen) return;
        DownloadState& s = it->second;
        if (o.code == "cancelled") {
            A.downloads.erase(it);
        } else if (!err.empty()) {
            s.phase = DownloadState::Failed;
            s.error = err;
            // The message belongs to this title's page; elsewhere the button shows it was not saved.
            if (onScreen(key)) A.status = err;
        } else {
            s.phase = DownloadState::Done;
            s.file = o.saved.file;
            s.copy = o.saved.copy;
            A.downloadListLoaded = false;
        }
        if (onScreen(key) || A.screen == Screen::Downloads) redraw();
    });
}

void freezeDownload(const std::string& kind, const std::string& workId, double fraction) {
    DownloadState& st = A.downloads[downloadKey(kind, workId)];
    st = DownloadState();
    st.phase = DownloadState::Downloading;
    st.fraction = fraction;
    st.gen = ++A.downloadGen;
    st.cancel = std::make_shared<std::atomic<bool>>(false);
    redraw();
}

void confirmRemove(const Download& d) {
    showPanel(trf("Remove “%1”?", {d.title.empty() ? kindName(d.kind) : d.title}),
              tr("The file is deleted from this Kindle. You can download it again at any time."),
              {{tr("Remove"), [d]() {
                    std::string docs = docsDir();
                    async<bool>([d, docs](std::string& e) { return removeDownload(*A.core, d, docs, e); },
                        [d](bool ok, std::string err) {
                            if (!ok) { A.status = err; redraw(); return; }
                            A.downloads.erase(downloadKey(d.kind, d.id));
                            auto& l = A.downloadList;
                            l.erase(std::remove_if(l.begin(), l.end(), [&](const Download& x) { return x.path == d.path; }), l.end());
                            A.status = tr("Removed.");
                            redraw();
                        });
                }},
               {tr("Cancel"), nullptr}});
}

void enterDownloads() {
    unsigned g = A.downloadListSlot.start();
    async<std::vector<Download>>([](std::string& e) { return listDownloads(*A.core, e); },
        [g](std::vector<Download> l, std::string e) {
            if (!A.downloadListSlot.finish(g, e)) return;
            A.downloadList = std::move(l);
            A.downloadListLoaded = true;
            redraw();
        });
}

// Every file saved on this device: title, by whom, what and how big, and Remove.
void drawDownloads(cairo_t* cr) {
    header(cr, tr("Downloads"), true);
    if (!A.downloadListLoaded) {
        centerMessage(cr, A.downloadListSlot.loading ? tr("Loading…") : A.downloadListSlot.err);
        return;
    }
    double x = px(MARGIN), w = A.W - 2 * px(MARGIN), y = contentTop() + px(10);
    if (A.downloadList.empty()) {
        centerMessage(cr, A.status.empty() ? tr("Nothing downloaded.\nSamples you get show up here.") : A.status);
        return;
    }
    const double rowH = px(160), bw = px(190);
    double bottom = contentBottom() - (A.status.empty() ? 0 : px(70));
    PageSpan span = paginate((int)A.downloadList.size(), (int)((bottom - y) / rowH));
    for (int i = span.from; i < span.to; ++i) {
        const Download& d = A.downloadList[i];
        std::string detail = kindName(d.kind);
        if (!d.creator.empty()) detail = d.creator + " · " + detail;
        if (d.size > 0) detail += " · " + formatSize(d.size);
        double tw = w - bw - px(30);
        text(cr, x, y + px(30), d.title.empty() ? kindName(d.kind) : d.title, TEXT_L, true, 0, tw, 1);
        text(cr, x, y + px(84), detail, TEXT_S, false, 0.35, tw, 1);
        Download copy = d;
        button(cr, x + w - bw, y + px(36), bw, px(88), tr("Remove"), false, [copy]() { confirmRemove(copy); });
        y += rowH;
        rule(cr, x, y - px(2), w, 0.85);
    }
    if (!A.status.empty()) text(cr, x, contentBottom() - px(60), A.status, TEXT_S, true, 0, w, 1);
    pager(cr, span.pages);
}
