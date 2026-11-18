// Offline tests against the recorded fixtures (mock = "all").
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include <sys/stat.h>

#include "biblo/biblo.h"
#include "../src/http.h"
#include "../src/mock.h"
#include "fake.h"

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } \
    } while (0)

using biblo::json;

static biblo::Config mockConfig(const std::string& state) {
    biblo::Config cfg;
    cfg.mock = "all";
    cfg.mockDir = BIBLO_MOCK_DIR;
    cfg.stateDir = state;
    cfg.agencyId = "746100";
    return cfg;
}

static biblo::Config liveConfig(const std::string& state) {
    biblo::Config cfg;
    cfg.baseUrl = "https://api.invalid/";
    cfg.stateDir = state;
    cfg.agencyId = "746100";
    return cfg;
}

// A live-mode server with a signed-in patron: login_code -> tokens, and an account.
static void patronRoutes(fake::Server& srv) {
    srv.on("POST v1/auth/login", fake::tokens("A1", "R1"));
    srv.on("GET v1/agencies/746100/account", json{{"data", {{"name", "Test Reader"}}}});
}

// Two CPR numbers with the same birth date mask the same ("010190-••••")
// but are different people.
static void testTwins() {
    fake::TempDir dir;
    biblo::Client c(mockConfig(dir.path));
    auto a = c.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    auto b = c.call("login", {{"card", "0101902222"}, {"pin", "1"}});
    CHECK(a.ok && b.ok);
    CHECK(a.data["id"] != b.data["id"]);
    CHECK(c.call("accounts", json::object()).data.size() == 2);
    CHECK(a.data["card"] == b.data["card"]);  // the same masked display
    auto again = c.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    CHECK(again.data["id"] == a.data["id"]);
    CHECK(c.call("accounts", json::object()).data.size() == 2);
    // The full card is never stored.
    std::string state = biblo::detail::readFile(dir.path + "/accounts.json");
    CHECK(state.find("0101901111") == std::string::npos);
}

// Accounts saved before cardHash existed match on the masked card once.
static void testCardMigration() {
    fake::TempDir dir;
    json store{{"accounts", {{{"id", "old1"}, {"mock", true}, {"signedIn", true}, {"agencyId", "746100"},
                              {"card", "010190-••••"}, {"seed", "account.json"}, {"name", "Old"}}}},
               {"active", "old1"}};
    biblo::detail::writeFileAtomic(dir.path + "/accounts.json", store.dump(), true);
    biblo::Client c(mockConfig(dir.path));
    auto r = c.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    CHECK(r.ok && r.data["id"] == "old1");
    json saved = json::parse(biblo::detail::readFile(dir.path + "/accounts.json"));
    CHECK(!saved["accounts"][0].value("cardHash", "").empty());
    // Now hashed, the twin is a new person.
    auto twin = c.call("login", {{"card", "0101902222"}, {"pin", "1"}});
    CHECK(twin.ok && twin.data["id"] != "old1");
}

// A sign-in from another process (a terminal `biblo-mcp login`) is seen by a
// long-running Client, and that Client's later saves keep it.
static void testReloadAndMerge() {
    fake::TempDir dir;
    biblo::Client server(mockConfig(dir.path));
    CHECK(server.call("accounts", json::object()).data.empty());
    {
        biblo::Client terminal(mockConfig(dir.path));
        CHECK(terminal.call("login", {{"card", "1111111111"}, {"pin", "1"}}).ok);
    }
    CHECK(server.call("accounts", json::object()).data.size() == 1);
    CHECK(server.signedIn());
    // Another login behind its back, then a save of its own.
    {
        biblo::Client terminal(mockConfig(dir.path));
        CHECK(terminal.call("login", {{"card", "2222222222"}, {"pin", "1"}}).ok);
    }
    // Without the reload, this save would write the one-account store back.
    CHECK(server.call("set_agency", {{"agency", "746100"}}).ok);
    biblo::Client fresh(mockConfig(dir.path));
    CHECK(fresh.call("accounts", json::object()).data.size() == 2);
    // A sign-out in one process is not undone by the other's next save.
    auto people = fresh.call("accounts", json::object()).data;
    CHECK(fresh.call("logout", {{"account", people[0]["id"]}}).ok);
    CHECK(server.call("set_agency", {{"agency", "746100"}}).ok);
    CHECK(biblo::Client(mockConfig(dir.path)).call("accounts", json::object()).data.size() == 1);
}

// Optional fields missing, or of the wrong type, degrade to defaults.
static void testMissingFields() {
    fake::TempDir dir;
    fake::Server srv;
    patronRoutes(srv);
    srv.on("GET v1/agencies/746100/account/quotas", json{{"data", nullptr}});
    srv.on("GET v1/agencies/746100/account/loans", json{{"data", {{{"id", "L1"}, {"record", "not an object"}}}}});
    srv.on("GET v1/agencies/746100/account/reservations", json{{"data", json::object()}});
    srv.on("GET v1/agencies/746100/configuration", json{{"data", {{"pincodeRules", nullptr}}}});
    srv.on("GET v1/agencies/746100/account/fees", json{{"data", {{{"feeId", "f"}, {"amountInDKK", "12.5"}}}}});
    srv.on("GET v1/user/messages", json{{"data", nullptr}});
    srv.on("GET v1/user/favorites", json{{"data", {1, 2}}});
    srv.on("GET v1/agencies/746100", json{{"data", "odd"}});
    biblo::Client c(liveConfig(dir.path));
    srv.attach(c);
    CHECK(c.call("login_code", {{"code", "x"}}).ok);
    auto acc = c.call("account", json::object());
    CHECK(acc.ok);
    CHECK(acc.data.value("pinLength", 0) == 4);
    CHECK(acc.data["quotas"].size() == 2);
    CHECK(acc.data.value("feesOutstanding", 0.0) == 12.5);
    auto loans = c.call("loans", json::object());
    CHECK(loans.ok && loans.data.size() == 1);
    CHECK(c.call("favorites", json::object()).ok);
    CHECK(c.call("messages", json::object()).ok);
    // knownPage with no data at all.
    srv.on("GET v1/agencies/746100/content/known-pages", json{{"nodata", true}});
    auto front = c.call("front_page", json::object());
    CHECK(!front.ok && front.code == "not_found");
    // A malformed escape in a link the server sent.
    srv.on("GET v1/agencies/746100/search/suggest",
           json{{"data", {{{"title", "x"}, {"url", "/v1/agencies/746100/search/works?q=%zz%4&type=%"}}}}});
    auto sug = c.call("suggest", {{"query", "x"}});
    CHECK(sug.ok && sug.data[0]["query"] == "%zz%4");
    CHECK(c.call("related", {{"url", "/v1/x?a=%G1&b=%"}}).code == "not_found");
}

static void testRefresh() {
    fake::TempDir dir;
    fake::Server srv;
    patronRoutes(srv);
    biblo::Client c(liveConfig(dir.path));
    srv.attach(c);
    CHECK(c.call("login_code", {{"code", "x"}}).ok);

    // 401 -> refresh -> the retry carries the new token.
    srv.on("POST v1/auth/token-refresh", fake::tokens("A2", "R2"));
    srv.on("GET v1/agencies/746100/account/loans", [](const fake::HttpRequest& r) {
        return fake::bearer(r) == "Bearer A2" ? fake::ok(json{{"data", json::array()}}) : fake::status(401);
    });
    auto r = c.call("loans", json::object());
    CHECK(r.ok);
    CHECK(srv.count("POST v1/auth/token-refresh") == 1);

    // The refresh cannot reach the server: a network error, still signed in.
    srv.on("GET v1/agencies/746100/account/loans", [](const fake::HttpRequest&) { return fake::status(401); });
    srv.on("POST v1/auth/token-refresh", [](const fake::HttpRequest&) { return fake::unreachable(); });
    r = c.call("loans", {{"account", c.call("session", json::object()).data["id"]}});
    CHECK(!r.ok && r.code == "network");
    CHECK(c.signedIn());

    // A 500 from the refresh is a server error, not an expired session.
    srv.on("POST v1/auth/token-refresh", [](const fake::HttpRequest&) { return fake::status(500); });
    srv.on("GET v1/agencies/746100/account/reservations", [](const fake::HttpRequest&) { return fake::status(401); });
    r = c.call("reservations", {{"account", c.call("session", json::object()).data["id"]}});
    CHECK(!r.ok && r.code == "server");
    CHECK(c.signedIn());

    // The refresh token is refused: that person is signed out.
    srv.on("POST v1/auth/token-refresh", [](const fake::HttpRequest&) { return fake::status(400); });
    srv.on("GET v1/agencies/746100/account/fees", [](const fake::HttpRequest&) { return fake::status(401); });
    r = c.call("fees", json::object());
    CHECK(!r.ok && r.code == "unauthorized");
    CHECK(!c.signedIn());
}

// One person's failure does not hide the others' loans.
static void testPartialLoans() {
    fake::TempDir dir;
    fake::Server srv;
    biblo::Client c(liveConfig(dir.path));
    srv.attach(c);
    srv.on("GET v1/agencies/746100/account", [](const fake::HttpRequest& r) {
        return fake::ok(json{{"data", {{"name", fake::bearer(r) == "Bearer A1" ? "One" : "Two"}}}});
    });
    srv.on("POST v1/auth/login", fake::tokens("A1", "R1"));
    CHECK(c.call("login_code", {{"code", "1"}}).ok);
    srv.on("POST v1/auth/login", fake::tokens("A2", "R2"));
    CHECK(c.call("login_code", {{"code", "2"}}).ok);
    CHECK(c.call("accounts", json::object()).data.size() == 2);
    json loan{{"id", "L"}, {"dueDate", "2026-12-01T00:00:00Z"}, {"record", {{"title", "T"}}}};
    srv.on("GET v1/agencies/746100/account/loans", [loan](const fake::HttpRequest& r) {
        return fake::bearer(r) == "Bearer A1" ? fake::ok(json{{"data", {loan}}}) : fake::status(500);
    });
    auto r = c.call("loans", json::object());
    CHECK(r.ok && r.code == "partial" && r.data.size() == 1);
    CHECK(r.error.find("Two") != std::string::npos);
    srv.on("GET v1/agencies/746100/account/loans", [](const fake::HttpRequest&) { return fake::status(500); });
    r = c.call("loans", json::object());
    CHECK(!r.ok && r.code == "server");
}

// Garbage and errors from the server become codes, not exceptions.
static void testServerErrors() {
    fake::TempDir dir;
    fake::Server srv;
    biblo::Client c(liveConfig(dir.path));
    srv.attach(c);
    srv.on("GET v1/agencies", [](const fake::HttpRequest&) { return fake::status(200, "<html>oops"); });
    auto r = c.call("agencies", json::object());
    CHECK(!r.ok && r.code == "server");
    srv.on("GET v1/agencies", [](const fake::HttpRequest&) { return fake::status(503, R"({"message":"Down"})"); });
    r = c.call("agencies", json::object());
    CHECK(!r.ok && r.code == "server" && r.error == "Down" && r.status == 503);
    srv.on("GET v1/agencies", json{{"data", {{{"id", 1}}, "x", {{"id", "2"}, {"name", "B"}}}}});
    r = c.call("agencies", json::object());
    CHECK(r.ok && r.data.size() == 3);
    srv.on("GET v1/agencies/746100/search/works", json{{"data", {{"hitcount", "many"}, {"works", {1, {{"id", "w"}}}}}}});
    r = c.call("search", {{"query", "x"}, {"limit", 1e300}});
    CHECK(r.ok && r.data["total"] == 0 && r.data["items"].size() == 2);
}

// mock = "all" sends nothing over the network, whatever is asked.
static void testOffline() {
    fake::TempDir dir;
    fake::Server srv;
    biblo::Client c(mockConfig(dir.path));
    srv.attach(c);
    CHECK(c.call("login", {{"card", "1234567890"}, {"pin", "1"}}).ok);
    c.call("login_code", {{"code", "x"}});
    c.call("loans", json::object());
    c.call("agencies", json::object());
    c.call("work", {{"id", "work-of:does-not-exist"}});
    c.call("logout", json::object());
    CHECK(srv.log.empty());
}

static void testRenewAllOrNothing() {
    fake::TempDir dir;
    biblo::Client c(mockConfig(dir.path));
    CHECK(c.call("login", {{"card", "1234567890"}, {"pin", "1"}}).ok);
    auto before = c.loans().data;
    auto r = c.call("renew", {{"loanIds", {"mock-loan-2", "mock-loan-1"}}});  // the second is not renewable
    CHECK(!r.ok && r.code == "not_renewable");
    CHECK(c.loans().data == before);
    CHECK(c.call("renew", {{"loanIds", {"mock-loan-2", "nope"}}}).code == "not_found");
    CHECK(c.loans().data == before);
}

// Without a state directory, demo patrons keep their state across switches.
static void testMemoryMockSwitch() {
    biblo::Config cfg = mockConfig("");
    biblo::Client c(cfg);
    auto first = c.call("login", {{"card", "1111111111"}, {"pin", "1"}}).data;
    auto msgs = c.call("messages", json::object()).data;
    CHECK(!msgs.empty());
    CHECK(c.call("delete_messages", {{"ids", {msgs[0]["id"]}}}).ok);
    c.call("login", {{"card", "2222222222"}, {"pin", "1"}});
    CHECK(c.call("switch_account", {{"id", first["id"]}}).ok);
    CHECK(c.call("messages", json::object()).data.size() == msgs.size() - 1);
}

// Every registered operation is documented, and every documented one exists.
static void testOperationTable() {
    biblo::Client c(mockConfig(""));
    auto registered = biblo::detail::ClientAccess::registered(c);
    CHECK(registered.size() == biblo::operationInfo().size());
    CHECK(c.operations().size() == biblo::operationInfo().size());
    for (const auto& op : biblo::operationInfo())
        for (const auto& e : op.errors) {
            bool known = false;
            for (const auto& k : biblo::errorCodes()) known |= k.code == e;
            CHECK(known);
        }
}

static void testFiles() {
    fake::TempDir dir;
    std::string p = dir.path + "/sub/secret.json";
    CHECK(biblo::detail::writeFileAtomic(p, "x", true));
    struct stat st{};
    CHECK(::stat(p.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(biblo::detail::readFile(p) == "x");
    CHECK(biblo::detail::writeFileAtomic(p, "yy", true));
    CHECK(biblo::detail::readFile(p) == "yy");
    size_t entries = 0;
    for (auto& e : std::filesystem::directory_iterator(dir.path + "/sub")) { (void)e; ++entries; }
    CHECK(entries == 1);  // no temporary left behind
    CHECK(biblo::detail::percentDecode("a%20b+c%zz%4") == "a b c%zz%4");
    CHECK(biblo::detail::queryValue("x?q=%E2%82%AC&t=a", "q") == "\xE2\x82\xAC");
}

int main() {
    char tmpl[] = "/tmp/biblo-test-XXXXXX";
    std::string state = mkdtemp(tmpl);
    biblo::Config cfg;
    cfg.mock = "all";
    cfg.mockDir = BIBLO_MOCK_DIR;
    cfg.stateDir = state;
    cfg.agencyId = "746100";
    biblo::Client c(cfg);

    auto front = c.frontPage();
    CHECK(front.ok);
    CHECK(!front.data["shelves"].empty());
    if (front.ok && !front.data["shelves"].empty()) CHECK(!front.data["shelves"][0]["items"].empty());

    auto search = c.search("orwell");
    CHECK(search.ok);
    CHECK(search.data.value("total", 0) > 0);
    // The second hit: the seeded account already has the first (1984) on loan.
    std::string workId = search.ok && search.data["items"].size() > 1 ? search.data["items"][1]["id"].get<std::string>() : "";
    CHECK(!workId.empty());

    auto work = c.work(workId);
    CHECK(work.ok);
    CHECK(!work.data.value("title", std::string()).empty());
    CHECK(work.data.contains("materialId"));

    CHECK(!c.loans().ok);  // signed out
    auto login = c.call("login", {{"card", "1234567890"}, {"pin", "0000"}});
    CHECK(login.ok);
    CHECK(c.signedIn());

    auto before = c.loans();
    CHECK(before.ok);
    size_t n = before.data.size();
    auto b = c.borrow(workId);
    CHECK(b.ok);
    CHECK(c.loans().data.size() == n + 1);
    CHECK(!c.borrow(workId).ok);  // already on loan
    auto again = c.work(workId);
    CHECK(again.data.contains("loan"));
    auto ret = c.call("return", {{"loanId", b.data["loanId"]}});
    CHECK(ret.ok);
    CHECK(c.loans().data.size() == n);

    // A second person on the same device.
    auto first = c.call("session", biblo::json::object()).data;
    auto second = c.call("login", {{"card", "0202024321"}, {"pin", "0000"}});
    CHECK(second.ok);
    CHECK(c.call("accounts", biblo::json::object()).data.size() == 2);
    CHECK(second.data["id"] != first["id"]);
    auto everyone = c.loans();  // default: everyone's loans, tagged
    CHECK(everyone.ok);
    CHECK(everyone.data.size() > n);
    bool tagged = !everyone.data.empty() && everyone.data[0].contains("account");
    CHECK(tagged);
    // Borrow on the first person's card while the second is active.
    auto napoleon = c.call("borrow", {{"id", workId}, {"account", first["id"]}});
    CHECK(napoleon.ok);
    auto mine = c.call("loans", {{"account", second.data["id"]}});
    bool inSecond = false;
    for (auto& l : mine.data) if (l["workId"] == workId) inSecond = true;
    CHECK(!inSecond);
    CHECK(c.call("session", biblo::json::object()).data["id"] == second.data["id"]);  // still active
    // The same title as audiobook is a loan of its own; twice is refused.
    auto audio = c.call("borrow", {{"id", workId}, {"account", first["id"]}, {"format", "audiobook"}});
    CHECK(audio.ok && audio.data["format"] == "audiobook");
    CHECK(c.call("borrow", {{"id", workId}, {"account", first["id"]}, {"format", "audiobook"}}).code == "already_loaned");
    if (audio.ok) CHECK(c.call("return", {{"loanId", audio.data["loanId"]}, {"account", first["id"]}}).ok);
    CHECK(c.call("return", {{"loanId", napoleon.data["loanId"]}, {"account", first["id"]}}).ok);
    CHECK(c.call("switch_account", {{"id", first["id"]}}).ok);
    CHECK(c.call("logout", {{"account", second.data["id"]}}).ok);
    CHECK(c.call("accounts", biblo::json::object()).data.size() == 1);

    // Messages, fees, renew, a ready reservation, contact details, PIN.
    auto msgs = c.call("messages", biblo::json::object());
    CHECK(msgs.ok && msgs.data.size() == 3);
    CHECK(c.call("message_seen", {{"id", msgs.data[0]["id"]}}).ok);
    auto fees = c.call("fees", biblo::json::object());
    CHECK(fees.ok && fees.data.size() == 1);
    biblo::json renewable;
    for (auto& l : c.call("loans", {{"account", first["id"]}}).data) if (l["renewable"] == true) renewable = l;
    CHECK(!renewable.is_null());
    if (!renewable.is_null()) {
        auto rn = c.call("renew", {{"loanId", renewable["loanId"]}});
        CHECK(rn.ok && rn.data.size() == 1 && rn.data[0]["dueDate"].get<int64_t>() > renewable["dueDate"].get<int64_t>());
        CHECK(!c.call("renew", {{"loanId", renewable["loanId"]}}).ok);  // only once
    }
    biblo::json ready;
    for (auto& r : c.reservations().data) if (r["status"] == "ready") ready = r;
    CHECK(!ready.is_null() && ready.contains("readyUntil"));
    if (!ready.is_null()) CHECK(c.call("convert_reservation", {{"reservationId", ready["reservationId"]}}).ok);
    CHECK(!c.call("change_pin", {{"old", "9999"}, {"new", "5678"}}).ok);
    CHECK(c.call("change_pin", {{"old", "1234"}, {"new", "5678"}}).ok);
    auto upd = c.call("update_contact", {{"phone", ""}});
    CHECK(upd.ok && !upd.data.contains("phone"));

    auto acct = c.account();
    CHECK(acct.data.value("blueMax", 0) == 30);
    CHECK(acct.data.value("feesOutstanding", 0.0) > 0);
    CHECK(acct.ok);
    CHECK(acct.data["quotas"].size() == 2);

    std::error_code ec;
    std::filesystem::remove_all(state, ec);

    testTwins();
    testCardMigration();
    testReloadAndMerge();
    testMissingFields();
    testRefresh();
    testPartialLoans();
    testServerErrors();
    testOffline();
    testRenewAllOrNothing();
    testMemoryMockSwitch();
    testFiles();
    testOperationTable();
    if (failures) { std::fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    std::puts("all tests passed");
    return 0;
}
