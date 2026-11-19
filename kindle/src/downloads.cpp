#include "downloads.h"

#include <glib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "core.h"
#include "i18n.h"
#include "text.h"

namespace fs = std::filesystem;
using biblo::json;

std::string downloadKey(const std::string& kind, const std::string& workId) { return kind + "|" + workId; }

std::vector<Download> toDownloads(const json& list) {
    std::vector<Download> out;
    if (!list.is_array()) return out;
    auto str = [](const json& j, const char* k) {
        auto it = j.find(k);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    auto num = [](const json& j, const char* k) {
        auto it = j.find(k);
        return it != j.end() && it->is_number() ? it->get<int64_t>() : int64_t(0);
    };
    for (const auto& d : list) {
        if (!d.is_object() || str(d, "path").empty()) continue;
        out.push_back({str(d, "kind"), str(d, "id"), str(d, "format"), str(d, "title"), str(d, "creator"),
                       str(d, "path"), num(d, "size"), num(d, "savedAt")});
    }
    return out;
}

double progressFraction(int64_t done, int64_t total) {
    if (total <= 0) return -1;
    return std::clamp(static_cast<double>(done) / static_cast<double>(total), 0.0, 1.0);
}

std::string percentText(double fraction) {
    if (fraction < 0) return "";
    int pct = static_cast<int>(std::clamp(fraction, 0.0, 1.0) * 100);
    return std::to_string(pct) + (i18n::danish() ? " %" : "%");
}

std::string formatSize(int64_t bytes) {
    char buf[32];
    if (bytes < 1000 * 1000) snprintf(buf, sizeof buf, "%lld KB", (long long)std::max<int64_t>(1, (bytes + 999) / 1000));
    else snprintf(buf, sizeof buf, "%.1f MB", bytes / 1e6);
    std::string s = buf;
    if (i18n::danish()) std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

std::string kindName(const std::string& kind) {
    if (kind == "sample") return tr("Sample");
    return kind;
}

bool ProgressThrottle::due(int64_t done, int64_t total, int64_t nowMs) {
    double f = progressFraction(done, total);
    bool last = total > 0 && done >= total;
    bool moved = f < 0 || last_ < 0 || f - last_ >= minStep_;
    if (!(first_ || last || (moved && nowMs - lastMs_ >= minMs_))) return false;
    first_ = false;
    last_ = f;
    lastMs_ = nowMs;
    return true;
}

std::string documentsDir(const std::string& dataDir) {
    const char* d = getenv("BIBLO_DOCUMENTS");
    return d && *d ? d : dataDir + "/documents";
}

std::vector<std::string> documentCopies(const Download& d, const std::string& docsDir) {
    // Each kind the app downloads names its copies here.
    if (d.kind == "sample") {
        std::string base = docsDir + "/" + sampleBase(d.title);
        return {base + ".azw3", base + ".epub"};
    }
    return {};
}

std::vector<Download> listDownloads(Core& core, std::string& err) {
    return toDownloads(core.call("downloads", json::object(), err));
}

DownloadState downloadOnDisk(Core& core, const std::string& kind, const std::string& workId, const std::string& docsDir) {
    DownloadState st;
    std::string err;
    for (const Download& d : toDownloads(core.call("downloads", {{"id", workId}}, err))) {
        if (d.kind != kind) continue;
        std::error_code ec;
        for (const std::string& c : documentCopies(d, docsDir))
            if (fs::exists(c, ec)) {
                st.phase = DownloadState::Done;
                st.file = d;
                st.copy = c;
                return st;
            }
    }
    return st;
}

// Runs `conv` (a command, possibly with arguments) on `epub`, writing into
// `outDir`; its stderr goes to `log`. No shell: the paths come from titles
// and must not be interpreted.
static bool convertSample(const std::string& conv, const std::string& epub, const std::string& outDir,
                          const std::string& log) {
    gint argc = 0;
    gchar** cmd = nullptr;
    if (!g_shell_parse_argv(conv.c_str(), &argc, &cmd, nullptr)) return false;
    std::vector<gchar*> argv(cmd, cmd + argc);
    std::string noPush = "--no-push", outFlag = "--out-dir";
    argv.push_back(noPush.data());
    argv.push_back(outFlag.data());
    argv.push_back(const_cast<gchar*>(outDir.c_str()));
    argv.push_back(const_cast<gchar*>(epub.c_str()));
    argv.push_back(nullptr);
    gchar* errText = nullptr;
    gint status = -1;
    GError* e = nullptr;
    bool ran = g_spawn_sync(nullptr, argv.data(), nullptr,
                            GSpawnFlags(G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL),
                            nullptr, nullptr, nullptr, &errText, &status, &e);
    g_strfreev(cmd);
    if (FILE* f = fopen(log.c_str(), "w")) {
        fputs(ran ? (errText ? errText : "") : (e ? e->message : "spawn failed"), f);
        fclose(f);
    }
    g_free(errText);
    if (e) g_error_free(e);
    return ran && g_spawn_check_exit_status(status, nullptr);
}

SavedSample saveSample(Core& core, const std::string& workId, const std::string& title, const std::string& docsDir,
                       const std::string& convert, biblo::Client::Progress progress, std::string& err, std::string& code) {
    SavedSample out;
    json r = core.call("sample", {{"id", workId}}, err, &code, std::move(progress));
    if (r.is_null()) return out;
    Download d;
    d.kind = "sample";
    d.id = workId;
    d.path = r.value("path", "");
    d.format = r.value("format", "");
    d.title = r.value("title", "");
    if (d.title.empty()) d.title = title;
    d.creator = r.value("creator", "");
    std::error_code ec;
    d.size = static_cast<int64_t>(fs::file_size(d.path, ec));
    if (ec) d.size = 0;
    std::string base = docsDir + "/" + sampleBase(d.title);
    fs::create_directories(docsDir, ec);
    if (!convert.empty()) {
        std::string tmp = core.dataDir() + "/tmp", outDir = tmp + "/conv";
        fs::remove_all(outDir, ec);
        fs::create_directories(outDir, ec);
        if (convertSample(convert, d.path, outDir, tmp + "/convert.log"))
            for (fs::directory_iterator it(outDir, ec), end; !ec && it != end; it.increment(ec))
                if (it->path().extension() == ".azw3") {
                    fs::rename(it->path(), base + ".azw3", ec);
                    if (ec) break;
                    out.file = d;
                    out.copy = base + ".azw3";
                    return out;
                }
        err = tr("Couldn't convert the sample for the Kindle (see convert.log)");
        return out;
    }
    fs::copy_file(d.path, base + ".epub", fs::copy_options::overwrite_existing, ec);
    if (ec) { err = trf("Couldn't save the sample: %1", {ec.message()}); return out; }
    out.file = d;
    out.copy = base + ".epub";
    return out;
}

bool removeDownload(Core& core, const Download& d, const std::string& docsDir, std::string& err) {
    std::string code;
    core.call("delete_download", {{"path", d.path}}, err, &code);
    // Gone already is as good as deleted; the copies still go.
    if (code == "not_found") err.clear();
    if (!err.empty()) return false;
    std::error_code ec;
    for (const std::string& c : documentCopies(d, docsDir)) fs::remove(c, ec);
    return true;
}
