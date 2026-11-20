#include <webkit2/webkit2.h>

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

#include "reader_protocol.h"

namespace {

constexpr char scheme[] = "biblo-reader";
constexpr char origin[] = "biblo-reader://viewer";
constexpr char documentPolicy[] =
    "default-src 'none'; script-src biblo-reader:; style-src biblo-reader: 'unsafe-inline'; "
    "img-src biblo-reader: data: blob:; font-src biblo-reader: data: blob:; "
    "frame-src 'self' about: blob:; connect-src biblo-reader:; base-uri biblo-reader:; "
    "form-action 'none'; object-src 'none'; media-src 'none'";
constexpr char bookPolicy[] =
    "default-src 'none'; style-src biblo-reader: 'unsafe-inline'; "
    "img-src biblo-reader: data: blob:; font-src biblo-reader: data: blob:; "
    "base-uri biblo-reader:; form-action 'none'";

void reply(WebKitURISchemeRequest* request, uint32_t status, const char* type,
           const char* csp, GInputStream* stream, gssize length) {
    auto* response = webkit_uri_scheme_response_new(stream, length);
    webkit_uri_scheme_response_set_content_type(response, type);
    webkit_uri_scheme_response_set_status(response, status, nullptr);
    auto* headers = soup_message_headers_new(SOUP_MESSAGE_HEADERS_RESPONSE);
    soup_message_headers_append(headers, "Content-Type", type);
    soup_message_headers_append(headers, "Cache-Control", "no-store");
    soup_message_headers_append(headers, "Content-Security-Policy", csp);
    soup_message_headers_append(headers, "X-Content-Type-Options", "nosniff");
    webkit_uri_scheme_response_set_http_headers(response, headers);
    webkit_uri_scheme_request_finish_with_response(request, response);
    g_object_unref(response);
    g_object_unref(stream);
}

void serve(WebKitURISchemeRequest* request, gpointer data) {
    const auto& assets = *static_cast<std::filesystem::path*>(data);
    const std::string uri = webkit_uri_scheme_request_get_uri(request);
    const std::string prefix = std::string(origin) + "/";
    const std::string path = uri.rfind(prefix, 0) == 0 ? uri.substr(prefix.size() - 1) : "";
    const auto* method = webkit_uri_scheme_request_get_http_method(request);
    const bool action = path == "/preferences" || path == "/ready";
    if (!method || std::strcmp(method, action ? "POST" : "GET") != 0) {
        reply(request, 405, "text/plain", bookPolicy, g_memory_input_stream_new(), 0);
        return;
    }
    const char* type = "text/plain";
    const char* file = nullptr;
    if (path == "/") { type = "text/html; charset=utf-8"; file = "index.html"; }
    else if (path == "/reader.css") { type = "text/css"; file = "reader.css"; }
    else if (path == "/reader.js") { type = "application/javascript"; file = "reader.js"; }
    else if (path == "/epub.min.js") { type = "application/javascript"; file = "epub.min.js"; }
    if (file) {
        gchar* contents = nullptr;
        gsize size = 0;
        if (g_file_get_contents((assets / file).c_str(), &contents, &size, nullptr)) {
            reply(request, 200, type, documentPolicy,
                  g_memory_input_stream_new_from_data(contents, size, g_free), size);
            return;
        }
    } else if (path == "/session" || action || path.rfind("/book/", 0) == 0) {
        std::string command = path.substr(0, path.find_first_of("?#"));
        if (path == "/preferences") {
            auto* body = webkit_uri_scheme_request_get_http_body(request);
            char payload[reader_protocol::maxSettings + 1];
            gsize size = 0;
            const bool valid = body && g_input_stream_read_all(body, payload, sizeof payload, &size, nullptr, nullptr)
                && size > 0 && size <= reader_protocol::maxSettings;
            if (body) g_object_unref(body);
            if (!valid || std::string_view(payload, size).find_first_of("\r\n") != std::string_view::npos) {
                reply(request, 400, type, bookPolicy, g_memory_input_stream_new(), 0);
                return;
            }
            command = reader_protocol::settingsCommand + std::string(payload, size);
        }
        command += '\n';
        reader_protocol::Response response{};
        if (command.size() < 4096 && command.find('\n') == command.size() - 1 &&
            reader_protocol::writeAll(STDOUT_FILENO, command.data(), command.size()) &&
            reader_protocol::readAll(STDIN_FILENO, &response, sizeof response) &&
            response.mediaTypeSize > 0 && response.mediaTypeSize < 128 &&
            response.bodySize <= reader_protocol::maxBody) {
            std::string mediaType(response.mediaTypeSize, '\0');
            auto* bytes = static_cast<char*>(g_malloc(response.bodySize + 1));
            if (reader_protocol::readAll(STDIN_FILENO, mediaType.data(), mediaType.size()) &&
                reader_protocol::readAll(STDIN_FILENO, bytes, response.bodySize)) {
                reply(request, response.status, mediaType.c_str(), bookPolicy,
                      g_memory_input_stream_new_from_data(bytes, response.bodySize, g_free), response.bodySize);
                return;
            }
            g_free(bytes);
        }
    }
    reply(request, 404, type, bookPolicy, g_memory_input_stream_new(), 0);
}

gboolean navigation(WebKitWebView*, WebKitPolicyDecision* decision, WebKitPolicyDecisionType type, gpointer) {
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) return FALSE;
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        auto* action = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision));
        const std::string uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
        if (uri == std::string(origin) + "/" || uri == "about:blank" || uri == "about:srcdoc" ||
            uri.rfind("blob:biblo-reader://viewer/", 0) == 0) return FALSE;
        if (uri == std::string(origin) + "/close") gtk_main_quit();
    }
    webkit_policy_decision_ignore(decision);
    return TRUE;
}

void stopView(GtkWidget*, gpointer) {
    if (gtk_main_level()) gtk_main_quit();
}

} // namespace

int main(int argc, char** argv) {
    // The catalogue owns the loan and must be alive throughout the viewing session.
    const auto parent = getppid();
    if (parent == 1 || prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parent) return EXIT_FAILURE;
    const rlimit noCore{0, 0};
    setrlimit(RLIMIT_CORE, &noCore);
    if (argc != 5 || !gtk_init_check(nullptr, nullptr)) return EXIT_FAILURE;
    // Size the reader in CSS pixels independently of the Kindle X server DPI.
    gdk_screen_set_resolution(gdk_screen_get_default(), 96.0);
    auto assets = std::filesystem::path(argv[0]).parent_path() / "reader";

    if (!std::filesystem::is_regular_file(assets / "epub.min.js")) return EXIT_FAILURE;
    auto* context = webkit_web_context_new_ephemeral();
    webkit_web_context_set_cache_model(context, WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER);
    auto* security = webkit_web_context_get_security_manager(context);
    webkit_security_manager_register_uri_scheme_as_secure(security, scheme);
    webkit_security_manager_register_uri_scheme_as_cors_enabled(security, scheme);
    webkit_web_context_register_uri_scheme(context, scheme, serve, &assets, nullptr);

    auto* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "Biblo Reader");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    const int width = std::atoi(argv[1]), height = std::atoi(argv[2]);
    gtk_window_set_default_size(GTK_WINDOW(window), width, height);
    gtk_window_move(GTK_WINDOW(window), std::atoi(argv[3]), std::atoi(argv[4]));
    auto* view = WEBKIT_WEB_VIEW(webkit_web_view_new_with_context(context));
    auto* settings = webkit_web_view_get_settings(view);
    webkit_settings_set_enable_html5_local_storage(settings, FALSE);
    webkit_settings_set_enable_html5_database(settings, FALSE);
    webkit_settings_set_enable_page_cache(settings, FALSE);
    webkit_settings_set_enable_plugins(settings, FALSE);
    webkit_settings_set_enable_write_console_messages_to_stdout(settings, FALSE);
    webkit_web_view_set_zoom_level(view, width / 480.0);
    g_signal_connect(window, "destroy", G_CALLBACK(stopView), nullptr);
    g_signal_connect(view, "decide-policy", G_CALLBACK(navigation), nullptr);
    g_signal_connect(view, "context-menu", G_CALLBACK(+[](WebKitWebView*, WebKitContextMenu*,
        GdkEvent*, WebKitHitTestResult*, gpointer) -> gboolean { return TRUE; }), nullptr);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(+[](WebKitWebView*,
        WebKitWebProcessTerminationReason, gpointer) { gtk_main_quit(); }), nullptr);
    gtk_container_add(GTK_CONTAINER(window), GTK_WIDGET(view));
    gtk_widget_show_all(window);
    webkit_web_view_load_uri(view, "biblo-reader://viewer/");
    gtk_main();
    gtk_widget_destroy(window);
    g_object_unref(context);
    return EXIT_SUCCESS;
}
