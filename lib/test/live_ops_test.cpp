// Live mode against a fake API (fake.h): tokens, refresh, errors, and
// answers with fields missing or of the wrong type.
#include "../src/client_access.h"
#include "../src/mock.h"
#include "support.h"

using fake::HttpRequest;

namespace {

struct Live {
    fake::TempDir dir;
    fake::Server srv;
    biblo::Client c{liveConfig(dir.path)};
    Live() {
        srv.attach(c);
        patronRoutes(srv);
    }
    void signIn() { REQUIRE(c.call("login_code", {{"code", "x"}}).ok); }
    std::string activeId() { return c.call("session", json::object()).data.value("id", ""); }
};

}  // namespace

TEST_CASE_FIXTURE(Live, "login_code stores tokens and the account name") {
    signIn();
    CHECK(c.signedIn());
    auto s = c.call("session", json::object()).data;
    CHECK(s["name"] == "Test Reader");
    CHECK(s["canReturn"] == false);
    // The auth client goes as HTTP Basic, the app's headers on every request.
    const HttpRequest& login = srv.log.front();
    CHECK_FALSE(login.basicAuth.first.empty());
    CHECK(login.headers.count("x-api-key") == 1);
    CHECK(srv.log.back().headers.at("Authorization") == "Bearer A1");
}

TEST_CASE_FIXTURE(Live, "a 401 refreshes the token and retries once") {
    signIn();
    srv.on("POST v1/auth/token-refresh", fake::tokens("A2", "R2"));
    srv.on("GET v1/agencies/746100/account/loans", [](const HttpRequest& r) {
        return fake::bearer(r) == "Bearer A2" ? fake::ok(json{{"data", json::array()}}) : fake::status(401);
    });
    auto r = c.call("loans", json::object());
    CHECK(r.ok);
    CHECK(srv.count("POST v1/auth/token-refresh") == 1);
    CHECK(srv.count("GET v1/agencies/746100/account/loans") == 2);
    // The new tokens are kept.
    CHECK(biblo::Client(liveConfig(dir.path)).signedIn());
}

TEST_CASE_FIXTURE(Live, "refresh failures: network and server errors keep the session") {
    signIn();
    srv.on("GET v1/agencies/746100/account/loans", [](const HttpRequest&) { return fake::status(401); });
    srv.on("POST v1/auth/token-refresh", [](const HttpRequest&) { return fake::unreachable(); });
    auto r = c.call("loans", {{"account", activeId()}});
    CHECK(r.code == "network");
    CHECK(c.signedIn());
    srv.on("POST v1/auth/token-refresh", [](const HttpRequest&) { return fake::status(500); });
    r = c.call("loans", {{"account", activeId()}});
    CHECK(r.code == "server");
    CHECK(c.signedIn());
    srv.on("POST v1/auth/token-refresh", json{{"no", "token"}});
    r = c.call("loans", {{"account", activeId()}});
    CHECK(r.code == "server");
    CHECK(c.signedIn());
}

TEST_CASE_FIXTURE(Live, "a refused refresh token signs just that person out") {
    signIn();
    srv.on("POST v1/auth/token-refresh", [](const HttpRequest&) { return fake::status(400); });
    srv.on("GET v1/agencies/746100/account/fees", [](const HttpRequest&) { return fake::status(401); });
    auto r = c.call("fees", json::object());
    CHECK(r.code == "unauthorized");
    CHECK_FALSE(c.signedIn());
}

TEST_CASE_FIXTURE(Live, "everyone's loans: one failing account does not hide the rest") {
    srv.on("GET v1/agencies/746100/account", [](const HttpRequest& r) {
        return fake::ok(json{{"data", {{"name", fake::bearer(r) == "Bearer A1" ? "One" : "Two"}}}});
    });
    signIn();
    srv.on("POST v1/auth/login", fake::tokens("A2", "R2"));
    signIn();
    REQUIRE(c.call("accounts", json::object()).data.size() == 2);
    // Failures are not remembered, so this first, then the partial case.
    srv.on("GET v1/agencies/746100/account/loans", [](const HttpRequest&) { return fake::status(500); });
    auto none = c.call("loans", json::object());
    CHECK_FALSE(none.ok);
    CHECK(none.code == "server");
    json loan{{"id", "L"}, {"dueDate", "2026-12-01T00:00:00Z"}, {"record", {{"title", "T"}}}};
    srv.on("GET v1/agencies/746100/account/loans", [loan](const HttpRequest& r) {
        return fake::bearer(r) == "Bearer A1" ? fake::ok(json{{"data", {loan}}}) : fake::status(500);
    });
    auto r = c.call("loans", json::object());
    REQUIRE(r.ok);
    CHECK(r.code == "partial");
    CHECK(r.data.size() == 1);
    CHECK(r.data[0]["account"]["name"] == "One");
    CHECK(r.error.find("Two") != std::string::npos);
}

TEST_CASE_FIXTURE(Live, "HTTP errors and garbage become codes") {
    srv.on("GET v1/agencies", [](const HttpRequest&) { return fake::status(200, "<html>oops"); });
    CHECK(c.call("agencies", json::object()).code == "server");
    srv.on("GET v1/agencies", [](const HttpRequest&) { return fake::status(503, R"({"message":"Down"})"); });
    auto r = c.call("agencies", json::object());  // the garbage was not cached
    CHECK(r.code == "server");
    CHECK(r.error == "Down");
    CHECK(r.status == 503);
    srv.on("GET v1/agencies", [](const HttpRequest&) { return fake::status(404); });
    CHECK(c.call("agencies", json::object()).code == "not_found");
    srv.on("GET v1/agencies", [](const HttpRequest&) { return fake::status(403); });
    CHECK(c.call("agencies", json::object()).code == "forbidden");
    srv.on("GET v1/agencies", [](const HttpRequest&) { return fake::status(422); });
    CHECK(c.call("agencies", json::object()).code == "rejected");
    srv.on("GET v1/agencies", [](const HttpRequest&) { return fake::unreachable(); });
    CHECK(c.call("agencies", json::object()).code == "network");
    srv.on("GET v1/agencies", json{{"data", {{{"id", 1}}, "x", {{"id", "2"}, {"name", "B"}}}}});
    r = c.call("agencies", json::object());
    REQUIRE(r.ok);
    CHECK(r.data.size() == 3);
    // Cached for a while: a second call sends nothing.
    size_t sent = srv.log.size();
    c.call("agencies", json::object());
    CHECK(srv.log.size() == sent);
}

TEST_CASE_FIXTURE(Live, "missing and mistyped optional fields degrade to defaults") {
    signIn();
    srv.on("GET v1/agencies/746100/account/quotas", json{{"data", nullptr}});
    srv.on("GET v1/agencies/746100/account/loans", json{{"data", {{{"id", "L1"}, {"record", "not an object"}}}}});
    srv.on("GET v1/agencies/746100/account/reservations", json{{"data", json::object()}});
    srv.on("GET v1/agencies/746100/configuration", json{{"data", {{"pincodeRules", nullptr}}}});
    srv.on("GET v1/agencies/746100/account/fees", json{{"data", {{{"feeId", "f"}, {"amountInDKK", "12.5"}}}}});
    srv.on("GET v1/user/messages", json{{"data", nullptr}});
    srv.on("GET v1/user/favorites", json{{"data", {1, 2}}});
    srv.on("GET v1/agencies/746100", json{{"data", "odd"}});
    auto acc = c.call("account", json::object());
    REQUIRE(acc.ok);
    CHECK(acc.data.value("pinLength", 0) == 4);
    CHECK(acc.data["quotas"].size() == 2);
    CHECK(acc.data.value("feesOutstanding", 0.0) == 12.5);
    CHECK(acc.data.value("loans", 0) == 1);
    auto loans = c.call("loans", json::object());
    REQUIRE(loans.ok);
    CHECK(loans.data.size() == 1);
    CHECK(c.call("favorites", json::object()).ok);
    CHECK(c.call("messages", json::object()).ok);
    srv.on("GET v1/agencies/746100/content/known-pages", json{{"nodata", true}});
    CHECK(c.call("front_page", json::object()).code == "not_found");
    srv.on("GET v1/agencies/746100/works/w", json{{"data", {{"variations", "x"}, {"creators", 3}}}});
    CHECK(c.call("work", {{"id", "w"}}).ok);
    CHECK(c.call("borrow", {{"id", "w"}}).code == "not_found");
    srv.on("GET v1/agencies/746100/search/works", json{{"data", {{"hitcount", "many"}, {"works", {1, {{"id", "w"}}}}}}});
    auto s = c.call("search", {{"query", "x"}, {"limit", 1e300}, {"offset", "3"}});
    REQUIRE(s.ok);
    CHECK(s.data["total"] == 0);
    CHECK(s.data["offset"] == 3);
    CHECK(s.data["items"].size() == 2);
}

TEST_CASE_FIXTURE(Live, "server links with malformed escapes") {
    srv.on("GET v1/agencies/746100/search/suggest",
           json{{"data", {{{"title", "x"}, {"url", "/v1/agencies/746100/search/works?q=%zz%4&type=%"}}}}});
    auto sug = c.call("suggest", {{"query", "x"}});
    REQUIRE(sug.ok);
    CHECK(sug.data[0]["query"] == "%zz%4");
    CHECK(c.call("related", {{"url", "/v1/x?a=%G1&b=%"}}).code == "not_found");
}

TEST_CASE_FIXTURE(Live, "borrow: duplicates and quota") {
    signIn();
    json work{{"data", {{"id", "w"}, {"variations", {{{"recordId", "r1"}, {"materialType", {{"category", "EBOOKS"}}}}}}}}};
    srv.on("GET v1/agencies/746100/works/w", work);
    srv.on("GET v1/agencies/746100/account/loans", json{{"data", json::array()}});
    srv.on("POST v1/agencies/746100/account/loans", [](const HttpRequest& r) {
        return json::parse(r.body).value("recordId", "") == "r1" ? fake::status(422) : fake::status(400);
    });
    CHECK(c.call("borrow", {{"id", "w"}}).code == "quota");
    srv.on("POST v1/agencies/746100/account/loans", [](const HttpRequest&) { return fake::status(409); });
    CHECK(c.call("borrow", {{"id", "w"}}).code == "already_loaned");
    srv.on("POST v1/agencies/746100/account/loans",
           json{{"data", {{"id", "L9"}, {"record", {{"workId", "w"}, {"recordId", "r1"}}}}}});
    auto b = c.call("borrow", {{"id", "w"}});
    REQUIRE(b.ok);
    CHECK(b.data["loanId"] == "L9");
    CHECK(c.call("return", {{"loanId", "L9"}}).code == "unsupported");
    CHECK(c.call("cancel_reservation", {{"reservationId", "x"}}).code == "not_found");
}

TEST_CASE_FIXTURE(Live, "sample: saved once, under a sanitised name, in the state directory") {
    srv.on("GET v1/agencies/746100/works/w",
           json{{"data", {{"id", "w"}, {"title", "T"}, {"creators", {"C"}},
                          {"variations", {{{"recordId", "870970-basis:1"}, {"isbn", "../../x"},
                                           {"materialType", {{"category", "EBOOKS"}}}}}}}}});
    srv.on("GET v1/agencies/746100/records/870970-basis:1/sample",
           json{{"data", {{"sampleUrl", "https://cdn.invalid/s.epub"}}}});
    int downloads = 0;
    biblo::detail::ClientAccess::setDownloader(c, [&](const std::string& url, std::string& body) {
        ++downloads;
        body = "PK epub from " + url;
        return std::string();
    });
    auto r = c.call("sample", {{"id", "w"}});
    REQUIRE(r.ok);
    CHECK(r.data["path"] == dir.path + "/samples/_.._x.epub");
    CHECK(r.data["creator"] == "C");
    CHECK(biblo::detail::readFile(r.data["path"]) == "PK epub from https://cdn.invalid/s.epub");
    CHECK(c.call("sample", {{"id", "w"}}).ok);
    CHECK(downloads == 1);  // already there
    biblo::detail::ClientAccess::setDownloader(c, [](const std::string&, std::string&) { return std::string("HTTP 403"); });
    CHECK(c.call("sample", {{"id", "w"}, {"format", "audiobook"}}).code == "not_found");  // no audiobook edition
}

TEST_CASE_FIXTURE(Live, "content pages are kept on disk; other answers are not") {
    const std::string page = "https://api.detdigitalefolkebibliotek.dk/v1/agencies/746100/content/pages/p1";
    srv.on("GET v1/agencies/746100/content/known-pages",
           json{{"data", {{"explore", {{"url", page}, {"title", "Forside"}}}}}});
    srv.on("GET v1/agencies/746100/content/pages/p1",
           json{{"data", {{"title", "Forside"},
                          {"elements", {{{"id", "e1"}, {"type", "AppContentElementMaterialSlider"}, {"title", "Nyt"},
                                         {"link", {{"url", page + "/shelf"}}}}}}}}});
    srv.on("GET v1/agencies/746100/content/pages/p1/shelf",
           json{{"data", {{"title", "Nyt"}, {"workResult", {{{"workId", "w1"}, {"titles", {{"full", {"Bog"}}}}}}}}}});
    srv.on("GET v1/agencies/746100/search/works", json{{"data", {{"hitcount", 0}, {"works", json::array()}}}});
    auto first = c.call("front_page", json::object());
    REQUIRE(first.ok);
    REQUIRE(first.data["shelves"].size() == 1);
    REQUIRE(c.call("search", {{"query", "x"}}).ok);

    // A new client on the same state directory, with the server out of reach.
    biblo::Client again{liveConfig(dir.path)};
    fake::Server down;
    down.attach(again);
    down.on("GET v1/agencies/746100/search/works", [](const HttpRequest&) { return fake::unreachable(); });
    auto cached = again.call("front_page", json::object());
    REQUIRE(cached.ok);
    CHECK(cached.data["shelves"][0]["items"].size() == 1);
    CHECK(down.log.empty());
    CHECK(again.call("search", {{"query", "x"}}).code == "network");
}

TEST_CASE_FIXTURE(Live, "signed-in answers: asked for once per screen, forgotten after a change") {
    signIn();
    srv.on("GET v1/agencies/746100/account/loans", json{{"data", json::array()}});
    srv.on("GET v1/agencies/746100/account/reservations", json{{"data", json::array()}});
    REQUIRE(c.call("loans", json::object()).ok);
    REQUIRE(c.call("reservations", json::object()).ok);
    REQUIRE(c.call("account", json::object()).ok);
    // My Loans' three calls: each signed-in path went out once, together.
    CHECK(srv.count("GET v1/agencies/746100/account/loans") == 1);
    CHECK(srv.count("GET v1/agencies/746100/account/reservations") == 1);
    CHECK(srv.count("GET v1/agencies/746100/account") == 1);
    // A change makes them stale.
    srv.on("POST v1/agencies/746100/account/loans/renew", json{{"data", json::array()}});
    c.call("renew", {{"loanId", "L1"}});
    REQUIRE(c.call("loans", json::object()).ok);
    CHECK(srv.count("GET v1/agencies/746100/account/loans") == 2);
}
