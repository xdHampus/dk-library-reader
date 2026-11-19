// biblo-mcp: Biblo (the Danish public libraries' e-book and audiobook app) as
// an MCP server, on top of libbiblo.
//
//   biblo-mcp                      the server, MCP over stdio
//   biblo-mcp login [--library ID] sign in with card number and PIN (in a terminal)
//   biblo-mcp logout [--all]       sign the active person (or everyone) out
//   biblo-mcp status               library, people signed in
//   biblo-mcp libraries [TEXT]     find a library's id
//
// Sign-in happens here in the terminal, never through the model: the PIN is
// read without echo, handed to libbiblo and forgotten; only the tokens are
// kept (in the state directory). The tools can then act for the people
// signed in, the way the apps do on a shared device.
//
// Environment: BIBLO_STATE (state directory), BIBLO_LIBRARY (library id for
// browsing before anyone signs in), BIBLO_MOCK=all|account and BIBLO_MOCK_DIR
// (demo data, as in the other front ends).

#include <biblo/biblo.h>

#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using biblo::json;
namespace fs = std::filesystem;

namespace {

// biblo-mcp is versioned with the library it is built from (lib/VERSION).
const char* const kVersion = biblo::version();
const char* kProtocols[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

std::string stateDir() {
    if (!env("BIBLO_STATE").empty()) return env("BIBLO_STATE");
    std::string home = env("HOME");
#ifdef __APPLE__
    return home + "/Library/Application Support/biblo-mcp";
#else
    std::string xdg = env("XDG_DATA_HOME");
    return (xdg.empty() ? home + "/.local/share" : xdg) + "/biblo-mcp";
#endif
}

// The recorded demo data: $BIBLO_MOCK_DIR, else share/biblo/mock next to the binary.
std::string mockDir() {
    if (!env("BIBLO_MOCK_DIR").empty()) return env("BIBLO_MOCK_DIR");
    std::error_code ec;
    fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) {
        fs::path p = exe.parent_path().parent_path() / "share" / "biblo" / "mock";
        if (fs::exists(p)) return p.string();
    }
    return "";
}

biblo::Config config() {
    biblo::Config cfg;
    cfg.userAgent = std::string("biblo-mcp/") + kVersion;
    cfg.stateDir = stateDir();
    cfg.mock = env("BIBLO_MOCK") == "live" ? "" : env("BIBLO_MOCK");
    cfg.mockDir = mockDir();
    cfg.agencyId = env("BIBLO_LIBRARY");
    std::error_code ec;
    fs::create_directories(cfg.stateDir, ec);
    return cfg;
}

// ------------------------------------------------------------------ tools

struct Tool {
    std::string name, title, description;
    json schema;                       // inputSchema
    bool readOnly = true, destructive = false, idempotent = true;
    std::string op;                    // the libbiblo operation
    std::function<json(const json&)> args;  // tool arguments -> operation arguments
};

json obj(std::initializer_list<std::pair<const std::string, json>> props, std::vector<std::string> required = {}) {
    json p = json::object();
    for (const auto& [k, v] : props) p[k] = v;
    json s{{"type", "object"}, {"properties", p}, {"additionalProperties", false}};
    if (!required.empty()) s["required"] = required;
    return s;
}
json str(const std::string& d) { return {{"type", "string"}, {"description", d}}; }
json boolean(const std::string& d) { return {{"type", "boolean"}, {"description", d}}; }
json integer(const std::string& d, int min, int max) {
    return {{"type", "integer"}, {"description", d}, {"minimum", min}, {"maximum", max}};
}
json format() {
    return {{"type", "string"}, {"enum", {"ebook", "audiobook"}}, {"description", "Which edition: the e-book (default) or the audiobook."}};
}
json person() { return str("Whose card: a person id from biblo_people. Default: the active person."); }
json same(const json& a) { return a.is_object() ? a : json::object(); }

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Case-insensitive substring match (ASCII; Danish letters match themselves).
bool nameMatches(const std::string& name, const std::string& query) {
    return query.empty() || lower(name).find(lower(query)) != std::string::npos;
}

// Checks tool arguments against the subset of JSON Schema the tools use:
// required, additionalProperties: false, and type/enum/minimum/maximum per
// property. "" when valid, else what is wrong.
std::string validate(const json& schema, const json& args) {
    if (!args.is_object()) return "arguments must be an object";
    const json& props = schema.at("properties");
    for (const auto& r : schema.value("required", json::array()))
        if (!args.contains(r.get<std::string>())) return "missing required argument " + r.get<std::string>();
    for (const auto& [k, v] : args.items()) {
        if (!props.contains(k)) return "unknown argument " + k;
        const json& p = props.at(k);
        std::string type = p.value("type", "");
        bool ok = type == "string" ? v.is_string()
                : type == "boolean" ? v.is_boolean()
                : type == "integer" ? v.is_number_integer() || v.is_number_unsigned()
                : type == "object" ? v.is_object()
                : true;
        if (!ok) return k + " must be " + (type == "integer" ? "an " : "a ") + type;
        if (p.contains("enum") && std::find(p["enum"].begin(), p["enum"].end(), v) == p["enum"].end())
            return k + " must be one of " + p["enum"].dump();
        if (type == "integer") {
            long long n = v.get<long long>();
            if (p.contains("minimum") && n < p["minimum"].get<long long>()) return k + " is too small";
            if (p.contains("maximum") && n > p["maximum"].get<long long>()) return k + " is too large";
        }
    }
    return "";
}

std::vector<Tool> tools() {
    std::vector<Tool> t;
    auto add = [&](Tool x) { t.push_back(std::move(x)); };

    // -- the catalogue (works signed out)
    add({"biblo_search", "Search the library",
         "Search the catalogue by title, author or subject. Returns works (id, title, creator, year, formats). "
         "E-books only unless ebooks_only is false. Use type from a biblo_suggest result for an exact author/subject/title search.",
         obj({{"query", str("What to search for")},
              {"type", {{"type", "string"}, {"enum", {"all", "creator", "subject", "title"}}, {"description", "Search only authors, subjects or titles"}}},
              {"ebooks_only", boolean("Only titles with an e-book (default true)")},
              {"filters", {{"type", "object"}, {"description", "From biblo_filters: {<filter id>: [<value key>, ...]}"}}},
              {"offset", integer("Skip this many results", 0, 10000)},
              {"limit", integer("How many (default 20)", 1, 50)}},
             {"query"}),
         true, false, true, "search", [](const json& a) {
             json o = same(a);
             json f = o.value("filters", json::object());
             if (o.value("ebooks_only", true)) f["materialTypesGeneral"] = json::array({"e-bøger"});
             o.erase("ebooks_only");
             if (!f.empty()) o["filters"] = f;
             if (o.value("type", "") == "all") o.erase("type");
             return o;
         }});
    add({"biblo_suggest", "Search suggestions",
         "Autocomplete for a partial query: authors, subjects and titles, each with the query and type to pass to biblo_search.",
         obj({{"query", str("What has been typed so far")}}, {"query"}), true, false, true, "suggest", same});
    add({"biblo_filters", "Filters for a search",
         "The filters Biblo offers for a query (language, genre, audience, age, author, year...), with value keys for biblo_search.",
         obj({{"query", str("The search query")}}, {"query"}), true, false, true, "facets", same});
    add({"biblo_title", "A title",
         "Everything about one work: description, formats, editions, availability, and (signed in) whether it is on loan, "
         "reserved or on the want-to-read list. Related lists come with a url for biblo_related.",
         obj({{"id", str("Work id, e.g. work-of:870970-basis:01572571")}}, {"id"}), true, false, true, "work", same});
    add({"biblo_related", "A related list",
         "A list linked from a title: more by the author, the series, readers also borrowed.",
         obj({{"url", str("The url from a related entry of biblo_title")}}, {"url"}), true, false, true, "related", same});
    add({"biblo_browse", "The library's front page",
         "Editorial shelves: the front page (discover) or the titles that are always available and never count toward the loan quota (always).",
         obj({{"section", {{"type", "string"}, {"enum", {"discover", "always"}}, {"description", "Default: discover"}}}}),
         true, false, true, "front_page", [](const json&) { return json{{"max", 10}}; }});
    add({"biblo_categories", "Categories", "The curated categories (Jul, Romaner, Børn, ...) with their ids.",
         obj({}), true, false, true, "categories", same});
    add({"biblo_category", "A category's shelves", "The shelves of one category.",
         obj({{"id", str("Category id from biblo_categories")}}, {"id"}), true, false, true, "category",
         [](const json& a) { json o = same(a); o["max"] = 12; return o; }});
    add({"biblo_libraries", "Libraries", "Every Biblo library (id, name). Search by name with query.",
         obj({{"query", str("Part of the name, e.g. Odense")}}), true, false, true, "agencies", same});
    add({"biblo_sample", "Get a free sample",
         "Download a title's free sample: an EPUB for the e-book, an MP3 for the audiobook. Returns the local file path. No loan needed.",
         obj({{"id", str("Work id")}, {"format", format()}}, {"id"}), false, false, true, "sample", same});

    // -- the people signed in
    add({"biblo_people", "People signed in",
         "The people signed in on this computer (id, name, masked card, active). Sign-in itself is done in a terminal with `biblo-mcp login`.",
         obj({}), true, false, true, "accounts", same});
    add({"biblo_switch_person", "Switch person", "Make another signed-in person the active one.",
         obj({{"id", str("Person id from biblo_people")}}, {"id"}), false, false, true, "switch_account", same});
    add({"biblo_account", "Card and quotas",
         "A person's library card: loans used and left (e-books, audiobooks, always-available), reservations, fees, unread messages.",
         obj({{"account", person()}}), true, false, true, "account", same});
    add({"biblo_loans", "Loans",
         "Current loans with due dates and whether they can be renewed. Without account: everyone's, each tagged with whose it is.",
         obj({{"account", person()}}), true, false, true, "loans", same});
    add({"biblo_reservations", "Reservations",
         "Reservations: ready to borrow (with the deadline) or waiting (queue position, expected date). Without account: everyone's.",
         obj({{"account", person()}}), true, false, true, "reservations", same});
    add({"biblo_want_to_read", "Want-to-read list", "The titles saved on the want-to-read list.",
         obj({{"account", person()}}), true, false, true, "favorites", same});
    add({"biblo_messages", "Messages", "Messages from the library (reservation ready, queue updates, news).",
         obj({{"account", person()}}), true, false, true, "messages", same});

    // -- actions on a card
    add({"biblo_borrow", "Borrow a title",
         "Borrow the e-book (or with format audiobook, the audiobook) on a person's card. Uses one of their loans for 30 days "
         "(always-available titles don't count) and cannot be returned early. Ask the user before calling this.",
         obj({{"id", str("Work id")}, {"format", format()}, {"account", person()}}, {"id"}),
         false, true, false, "borrow", same});
    add({"biblo_reserve", "Reserve a title",
         "Join the queue for a title whose copies are all out. Refused if it is available now (borrow it instead). Ask the user first.",
         obj({{"id", str("Work id")}, {"format", format()}, {"account", person()}}, {"id"}),
         false, false, false, "reserve", same});
    add({"biblo_borrow_reserved", "Borrow a ready reservation",
         "Turn a reservation that is ready into a loan. Ask the user first.",
         obj({{"reservationId", str("From biblo_reservations")}, {"account", person()}}, {"reservationId"}),
         false, true, false, "convert_reservation", same});
    add({"biblo_cancel_reservation", "Cancel a reservation", "Leave the queue for a title. Ask the user first.",
         obj({{"reservationId", str("From biblo_reservations")}, {"account", person()}}, {"reservationId"}),
         false, true, true, "cancel_reservation", same});
    add({"biblo_renew", "Renew a loan", "Extend a loan that can be renewed (renewable in biblo_loans).",
         obj({{"loanId", str("From biblo_loans")}, {"account", person()}}, {"loanId"}),
         false, false, false, "renew", same});
    add({"biblo_set_want_to_read", "Add to or remove from want to read", "Put a title on the want-to-read list, or take it off.",
         obj({{"id", str("Work id")}, {"on", boolean("true to add, false to remove")}, {"account", person()}}, {"id", "on"}),
         false, false, true, "favorite", same});
    return t;
}

// ------------------------------------------------------------------ MCP over stdio

class Server {
public:
    Server() : client_(config()), tools_(tools()) {}

    void run() {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            json msg;
            try {
                msg = json::parse(line);
            } catch (const std::exception&) {
                send({{"jsonrpc", "2.0"}, {"id", nullptr}, {"error", {{"code", -32700}, {"message", "Parse error"}}}});
                continue;
            }
            if (msg.is_array()) {  // a batch (older protocol versions)
                json out = json::array();
                for (const auto& m : msg) if (auto r = handle(m); !r.is_null()) out.push_back(r);
                if (!out.empty()) send(out);
            } else if (auto r = handle(msg); !r.is_null()) {
                send(r);
            }
        }
    }

private:
    biblo::Client client_;
    std::vector<Tool> tools_;

    static void send(const json& j) {
        std::cout << j.dump(-1, ' ', false, json::error_handler_t::replace) << "\n" << std::flush;
    }

    // One JSON-RPC message -> its response (null for a notification). Never
    // throws: malformed input gets a JSON-RPC error, not a crash.
    json handle(const json& m) {
        if (!m.is_object()) return error(nullptr, -32600, "Invalid request");
        bool notification = !m.contains("id");
        json id = notification ? json(nullptr) : m["id"];
        try {
            return dispatch(m, id, notification);
        } catch (const json::exception& e) {
            return notification ? json() : error(id, -32602, std::string("Invalid params: ") + e.what());
        } catch (const std::exception& e) {
            return notification ? json() : error(id, -32603, std::string("Internal error: ") + e.what());
        }
    }

    json dispatch(const json& m, const json& id, bool notification) {
        if (!id.is_null() && !id.is_string() && !id.is_number()) return error(nullptr, -32600, "Invalid request: bad id");
        const json& methodJ = m.contains("method") ? m["method"] : json();
        if (!methodJ.is_string() || methodJ.get<std::string>().empty())
            return notification ? json() : error(id, -32600, "Invalid request: method must be a string");
        std::string method = methodJ.get<std::string>();
        json params = m.contains("params") ? m["params"] : json::object();
        if (params.is_null()) params = json::object();
        if (!params.is_object()) return notification ? json() : error(id, -32602, "Invalid params: params must be an object");
        if (notification) return json();  // notifications/initialized, cancelled, ...
        if (method == "initialize") return reply(id, initialize(params));
        if (method == "ping") return reply(id, json::object());
        if (method == "tools/list") return reply(id, listTools());
        if (method == "tools/call") return callTool(id, params);
        if (method == "resources/list") return reply(id, {{"resources", json::array()}});
        if (method == "prompts/list") return reply(id, {{"prompts", json::array()}});
        return error(id, -32601, "Method not found: " + method);
    }

    static json reply(const json& id, const json& result) { return {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}; }
    static json error(const json& id, int code, const std::string& message) {
        return {{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}};
    }

    json initialize(const json& params) {
        std::string asked = params.contains("protocolVersion") && params["protocolVersion"].is_string()
                                ? params["protocolVersion"].get<std::string>() : "";
        std::string version = kProtocols[0];
        for (const char* p : kProtocols) if (asked == p) version = p;
        auto session = client_.call("session", json::object());
        std::string who = session.ok && session.data.contains("name") ? session.data.value("name", "") : "";
        return {{"protocolVersion", version},
                {"capabilities", {{"tools", {{"listChanged", false}}}}},
                {"serverInfo", {{"name", "biblo"}, {"title", "Biblo"}, {"version", kVersion}}},
                {"instructions",
                 "Biblo is the Danish public libraries' e-book and audiobook lending service. Search and browse work for "
                 "anyone; loans, reservations and borrowing need a person signed in with `biblo-mcp login` in a terminal "
                 "(never ask for a card number or PIN in chat). Several people can be signed in (a household); patron "
                 "tools take an optional account. Borrowing uses a loan for 30 days and cannot be undone: confirm with "
                 "the user before biblo_borrow, biblo_reserve, biblo_borrow_reserved or biblo_cancel_reservation. Reading "
                 "or listening to a loan happens in the Biblo app; samples can be downloaded here."}};
    }

    json listTools() {
        json list = json::array();
        for (const auto& t : tools_) {
            list.push_back({{"name", t.name},
                            {"title", t.title},
                            {"description", t.description},
                            {"inputSchema", t.schema},
                            {"annotations", {{"title", t.title},
                                             {"readOnlyHint", t.readOnly},
                                             {"destructiveHint", t.destructive},
                                             {"idempotentHint", t.idempotent},
                                             {"openWorldHint", true}}}});
        }
        return {{"tools", list}};
    }

    json callTool(const json& id, const json& params) {
        if (!params.contains("name") || !params["name"].is_string())
            return error(id, -32602, "Invalid params: name must be a string");
        std::string name = params["name"].get<std::string>();
        json args = params.contains("arguments") && !params["arguments"].is_null() ? params["arguments"] : json::object();
        for (const auto& t : tools_) {
            if (t.name != name) continue;
            // Bad arguments are a tool error, so the model sees what to fix.
            if (std::string bad = validate(t.schema, args); !bad.empty())
                return reply(id, {{"content", {{{"type", "text"}, {"text", "Invalid arguments: " + bad}}}}, {"isError", true}});
            std::string op = t.op;
            if (name == "biblo_browse" && args.value("section", "") == "always") op = "always_loanable";
            json opArgs = t.args ? t.args(args) : args;
            biblo::Result r = client_.call(op, opArgs);
            if (name == "biblo_libraries" && r.ok && args.contains("query")) {
                // A simple name filter, so the model needn't read 100 libraries.
                std::string q = args.value("query", "");
                json keep = json::array();
                for (const auto& a : r.data)
                    if (nameMatches(a.value("name", ""), q)) keep.push_back(a);
                r.data = keep;
            }
            json content = json::array();
            if (r.ok) {
                content.push_back({{"type", "text"}, {"text", r.data.dump(-1, ' ', false, json::error_handler_t::replace)}});
                // Some people's loans or reservations could not be loaded.
                if (r.code == "partial") content.push_back({{"type", "text"}, {"text", "Note: " + r.error}});
                json result{{"content", content}, {"isError", false}};
                if (r.data.is_object()) result["structuredContent"] = r.data;
                else result["structuredContent"] = {{"items", r.data}};
                return reply(id, result);
            }
            std::string msg = r.error.empty() ? "Biblo refused (" + r.code + ")" : r.error;
            if (r.code == "unauthorized") msg += ". Sign in by running `biblo-mcp login` in a terminal.";
            if (r.code == "no_library") msg += ". Run `biblo-mcp login` (or set BIBLO_LIBRARY) to choose the library.";
            content.push_back({{"type", "text"}, {"text", msg + (r.code.empty() ? "" : " [" + r.code + "]")}});
            return reply(id, {{"content", content}, {"isError", true}});
        }
        return error(id, -32602, "Unknown tool: " + name);
    }
};

// ------------------------------------------------------------------ terminal commands

std::string ask(const std::string& prompt, bool secret) {
    std::cerr << prompt << std::flush;
    termios old{};
    bool tty = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &old) == 0;
    if (secret && tty) {
        termios quiet = old;
        quiet.c_lflag &= ~ECHO;
        tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
    }
    std::string v;
    std::getline(std::cin, v);
    if (secret && tty) { tcsetattr(STDIN_FILENO, TCSANOW, &old); std::cerr << "\n"; }
    while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v;
}

int libraries(biblo::Client& c, const std::string& q) {
    auto r = c.call("agencies", json::object());
    if (!r.ok) { std::cerr << r.error << "\n"; return 1; }
    for (const auto& a : r.data) {
        std::string name = a.value("name", "");
        if (nameMatches(name, q)) std::cout << a.value("id", "") << "  " << name << "\n";
    }
    return 0;
}

int status(biblo::Client& c) {
    auto s = c.call("session", json::object());
    auto people = c.call("accounts", json::object());
    std::cout << "State:   " << stateDir() << "\n";
    if (s.ok && !s.data.value("agencyId", "").empty()) std::cout << "Library: " << s.data.value("agencyId", "") << "\n";
    if (!people.ok || people.data.empty()) { std::cout << "Nobody is signed in. Run `biblo-mcp login`.\n"; return 0; }
    for (const auto& p : people.data)
        std::cout << (p.value("active", false) ? "* " : "  ") << p.value("name", "") << "  " << p.value("card", "") << "\n";
    return 0;
}

int login(biblo::Client& c, std::string library) {
    if (library.empty()) {
        auto s = c.call("session", json::object());
        library = s.ok ? s.data.value("agencyId", "") : "";
    }
    if (library.empty()) {
        std::string q = ask("Your library (part of the name, e.g. Odense): ", false);
        auto r = c.call("agencies", json::object());
        std::vector<json> hits;
        if (r.ok) for (const auto& a : r.data)
            if (nameMatches(a.value("name", ""), q)) hits.push_back(a);
        if (hits.empty()) { std::cerr << "No library matches \"" << q << "\". `biblo-mcp libraries` lists them.\n"; return 1; }
        if (hits.size() > 1) {
            for (size_t i = 0; i < hits.size() && i < 20; ++i) std::cerr << "  " << i + 1 << ". " << hits[i].value("name", "") << "\n";
            std::string n = ask("Which one? ", false);
            size_t k = std::strtoul(n.c_str(), nullptr, 10);
            if (k < 1 || k > hits.size()) { std::cerr << "No such choice.\n"; return 1; }
            library = hits[k - 1].value("id", "");
        } else {
            library = hits[0].value("id", "");
        }
        std::cerr << "Library: " << library << "\n";
    }
    c.call("set_agency", {{"agency", library}});
    std::string card = ask("Card number or CPR: ", false);
    std::string pin = ask("PIN: ", true);
    auto r = c.call("login", {{"card", card}, {"pin", pin}, {"agency", library}});
    for (auto& ch : pin) ch = 0;
    if (!r.ok) { std::cerr << "Sign-in failed: " << r.error << "\n"; return 1; }
    std::cout << "Signed in as " << r.data.value("name", "") << ".\n";
    return 0;
}

int logout(biblo::Client& c, bool all) {
    auto people = c.call("accounts", json::object());
    if (!people.ok || people.data.empty()) { std::cout << "Nobody is signed in.\n"; return 0; }
    for (const auto& p : people.data)
        if (all || p.value("active", false)) {
            c.call("logout", {{"account", p.value("id", "")}});
            std::cout << "Signed out " << p.value("name", "") << ".\n";
        }
    return 0;
}

void usage() {
    std::cout << "biblo-mcp " << kVersion << " (libbiblo " << biblo::version() << ")\n\n"
              << "  biblo-mcp                       run the MCP server (stdio)\n"
              << "  biblo-mcp login [--library ID]  sign in with card number and PIN\n"
              << "  biblo-mcp logout [--all]        sign out the active person (or everyone)\n"
              << "  biblo-mcp status                library and people signed in\n"
              << "  biblo-mcp libraries [TEXT]      library ids\n"
              << "  biblo-mcp tools                 list the tools as JSON\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> a(argv + 1, argv + argc);
    if (a.empty() || a[0] == "serve") {
        Server().run();
        return 0;
    }
    std::string cmd = a[0];
    if (cmd == "-h" || cmd == "--help" || cmd == "help") { usage(); return 0; }
    if (cmd == "--version") { std::cout << kVersion << "\n"; return 0; }
    if (cmd == "tools") {
        json list = json::array();
        for (const auto& t : tools()) list.push_back({{"name", t.name}, {"description", t.description}, {"inputSchema", t.schema}});
        std::cout << list.dump(2) << "\n";
        return 0;
    }
    if (cmd == "check-tools") {
        // Every tool maps to an operation the library has (ctest mcp-tools).
        biblo::Client c(biblo::Config{});
        auto ops = c.operations();
        int bad = 0;
        for (const auto& t : tools()) {
            for (const std::string& op : {t.op, std::string(t.name == "biblo_browse" ? "always_loanable" : t.op)})
                if (std::find(ops.begin(), ops.end(), op) == ops.end()) {
                    std::cerr << t.name << ": no operation " << op << "\n";
                    ++bad;
                }
            if (!t.schema.is_object() || !t.schema.contains("properties")) {
                std::cerr << t.name << ": no input schema\n";
                ++bad;
            }
        }
        if (bad == 0) std::cout << tools().size() << " tools, all backed by libbiblo operations\n";
        return bad == 0 ? 0 : 1;
    }
    biblo::Client c(config());
    if (cmd == "status") return status(c);
    if (cmd == "libraries") return libraries(c, a.size() > 1 ? a[1] : "");
    if (cmd == "login") return login(c, a.size() > 2 && a[1] == "--library" ? a[2] : "");
    if (cmd == "logout") return logout(c, a.size() > 1 && a[1] == "--all");
    usage();
    return 2;
}
