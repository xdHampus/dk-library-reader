#include "reader_view.h"
#include "reader_protocol.h"
#include "reader_settings.h"

#include <csignal>
#include <filesystem>
#include <string>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;

struct ReaderSession {
    Core& core;
    const biblo::json args;
    biblo::json info;
    GMainLoop* loop;
    GPid pid;
    int fd;
    ReaderExit result = ReaderExit::Failed;
    bool closing = false;
};

void respond(int fd, uint32_t status, const std::string& type, const std::string& body) {
    const reader_protocol::Response header{status, static_cast<uint32_t>(type.size()),
                                           static_cast<uint32_t>(body.size())};
    if (!reader_protocol::writeAll(fd, &header, sizeof header) ||
        !reader_protocol::writeAll(fd, type.data(), type.size())) return;
    reader_protocol::writeAll(fd, body.data(), body.size());
}

gboolean serveReader(GIOChannel* channel, GIOCondition condition, gpointer data) {
    auto& session = *static_cast<ReaderSession*>(data);
    if (!(condition & G_IO_IN)) return G_SOURCE_REMOVE;
    gchar* raw = nullptr;
    gsize size = 0, ending = 0;
    const auto read = g_io_channel_read_line(channel, &raw, &size, &ending, nullptr);
    if (read == G_IO_STATUS_AGAIN) return G_SOURCE_CONTINUE;
    const std::string request = raw && size < 4096 ? std::string(raw, ending) : std::string{};
    g_free(raw);
    if (read != G_IO_STATUS_NORMAL || request.empty()) return G_SOURCE_REMOVE;

    std::string ignored, bytes, type;
    if (session.core.call("loan_reader_status", session.args, ignored).is_null()) {
        respond(session.fd, 410, "text/plain", "");
        session.result = ReaderExit::Expired;
        kill(session.pid, SIGTERM);
    } else if (request == "/session") {
        respond(session.fd, 200, "application/json", session.info.dump());
    } else if (request.rfind(reader_protocol::settingsCommand, 0) == 0) {
        const auto body = request.substr(sizeof reader_protocol::settingsCommand - 1);
        const auto settings = body.size() <= reader_protocol::maxSettings
            ? ReaderSettings::fromJson(biblo::json::parse(body, nullptr, false))
            : std::nullopt;
        if (!settings) respond(session.fd, 400, "text/plain", "");
        else if (!settings->save(session.core.dataDir())) respond(session.fd, 500, "text/plain", "");
        else {
            session.info["preferences"] = settings->toJson();
            respond(session.fd, 200, "application/json", "{}");
        }
    } else if (request == "/ready") {
        session.result = ReaderExit::Closed;
        respond(session.fd, 200, "application/json", "{}");
    } else if (request.rfind("/book/", 0) == 0 &&
               session.core.loanResource(session.args["reader"].get_ref<const std::string&>(),
                                         request.substr(6), bytes, type)) {
        respond(session.fd, 200, type, bytes);
    } else {
        respond(session.fd, 404, "text/plain", "");
    }
    return G_SOURCE_CONTINUE;
}

gboolean checkExpiry(gpointer data) {
    auto& session = *static_cast<ReaderSession*>(data);
    std::string unused;
    if (!session.core.call("loan_reader_status", session.args, unused).is_null()) return G_SOURCE_CONTINUE;
    session.result = ReaderExit::Expired;
    kill(session.pid, SIGTERM);
    return G_SOURCE_CONTINUE;
}

void readerExited(GPid, gint, gpointer data) {
    auto& session = *static_cast<ReaderSession*>(data);
    g_main_loop_quit(session.loop);
}

gboolean parentClosing(GtkWidget*, GdkEvent*, gpointer data) {
    auto& session = *static_cast<ReaderSession*>(data);
    session.closing = true;
    kill(session.pid, SIGTERM);
    return TRUE;
}

} // namespace

ReaderExit runReaderView(GtkWindow* parent, Core& core, const std::string& title,
                         const biblo::json& book, const biblo::json& labels) {
    const auto package = book.value("packagePath", "");
    if (package.empty()) return ReaderExit::Failed;
    gchar* escaped = g_uri_escape_string(package.c_str(), "/", FALSE);
    if (!escaped) return ReaderExit::Failed;
    const std::string url = std::string("/book/") + escaped;
    g_free(escaped);

    std::error_code error;
    const auto executable = fs::read_symlink("/proc/self/exe", error);
    if (error) return ReaderExit::Failed;
    const auto viewer = (executable.parent_path() / "biblo-reader").string();
    int width = 0, height = 0, x = 0, y = 0;
    gtk_window_get_size(parent, &width, &height);
    gtk_window_get_position(parent, &x, &y);
    const auto w = std::to_string(width), h = std::to_string(height);
    const auto left = std::to_string(x), top = std::to_string(y);
    const char* const args[] = {viewer.c_str(), w.c_str(), h.c_str(), left.c_str(), top.c_str(), nullptr};

    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0) return ReaderExit::Failed;
    const auto pid = fork();
    if (pid == 0) {
        close(sockets[0]);
        if (dup2(sockets[1], STDIN_FILENO) < 0 || dup2(sockets[1], STDOUT_FILENO) < 0) _exit(126);
        close(sockets[1]);
        execv(viewer.c_str(), const_cast<char* const*>(args));
        _exit(127);
    }
    close(sockets[1]);
    if (pid < 0) {
        close(sockets[0]);
        return ReaderExit::Failed;
    }

    GMainLoop* loop = g_main_loop_new(nullptr, FALSE);
    ReaderSession session{core, {{"reader", book.value("reader", "")}},
        {{"title", title}, {"labels", labels}, {"package", url},
         {"preferences", ReaderSettings::load(core.dataDir()).toJson()}},
        loop, pid, sockets[0]};
    auto* channel = g_io_channel_unix_new(sockets[0]);
    g_io_channel_set_encoding(channel, nullptr, nullptr);
    // Each request is a single line sent before the viewer waits for a response.
    const auto watch = g_io_add_watch(channel, GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR),
                                     serveReader, &session);
    g_child_watch_add(pid, readerExited, &session);
    const auto timer = g_timeout_add(500, checkExpiry, &session);
    gtk_widget_set_sensitive(GTK_WIDGET(parent), FALSE);
    const auto closeHandler = g_signal_connect(parent, "delete-event", G_CALLBACK(parentClosing), &session);
    g_main_loop_run(loop);
    g_signal_handler_disconnect(parent, closeHandler);
    gtk_widget_set_sensitive(GTK_WIDGET(parent), TRUE);
    g_source_remove(timer);
    if (g_main_context_find_source_by_id(nullptr, watch)) g_source_remove(watch);
    g_io_channel_unref(channel);
    close(sockets[0]);
    g_main_loop_unref(loop);
    if (session.closing) gtk_main_quit();
    else gtk_window_present(parent);
    return session.result;
}
