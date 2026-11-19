// The operations against the recorded catalogue and demo patrons (mock = "all").
#include "../src/client_access.h"
#include "support.h"

namespace {

struct Fixture {
    fake::TempDir dir;
    biblo::Client c{mockConfig(dir.path)};
    // The second Orwell hit: the seeded account already has the first (1984) on loan.
    std::string workId() {
        auto s = c.search("orwell");
        REQUIRE(s.ok);
        REQUIRE(s.data["items"].size() > 1);
        return s.data["items"][1]["id"].get<std::string>();
    }
    json login(const std::string& card = "1234567890") {
        auto r = c.call("login", {{"card", card}, {"pin", "0000"}});
        REQUIRE(r.ok);
        return r.data;
    }
};

}  // namespace

TEST_CASE_FIXTURE(Fixture, "catalogue: front page, search, work") {
    auto front = c.frontPage();
    REQUIRE(front.ok);
    REQUIRE_FALSE(front.data["shelves"].empty());
    CHECK_FALSE(front.data["shelves"][0]["items"].empty());
    auto search = c.search("orwell");
    REQUIRE(search.ok);
    CHECK(search.data.value("total", 0) > 0);
    auto work = c.work(workId());
    REQUIRE(work.ok);
    CHECK_FALSE(work.data.value("title", std::string()).empty());
    CHECK(work.data.contains("materialId"));
    CHECK(c.call("search", {{"query", ""}}).code == "rejected");
    CHECK(c.call("nope", json::object()).code == "unknown_operation");
    CHECK(c.call("work", {{"id", "work-of:not-recorded"}}).code == "offline");
}

TEST_CASE_FIXTURE(Fixture, "borrow, the loan shows on the work, return") {
    std::string id = workId();
    CHECK_FALSE(c.loans().ok);  // signed out
    CHECK(c.loans().code == "unauthorized");
    login();
    CHECK(c.signedIn());
    size_t n = c.loans().data.size();
    auto b = c.borrow(id);
    REQUIRE(b.ok);
    CHECK(c.loans().data.size() == n + 1);
    CHECK(c.borrow(id).code == "already_loaned");
    CHECK(c.work(id).data.contains("loan"));
    CHECK(c.call("return", {{"loanId", b.data["loanId"]}}).ok);
    CHECK(c.loans().data.size() == n);
    CHECK(c.call("return", {{"loanId", "nope"}}).code == "not_found");
}

TEST_CASE_FIXTURE(Fixture, "two people on one device") {
    std::string id = workId();
    json first = login();
    json second = login("0202024321");
    CHECK(second["id"] != first["id"]);
    CHECK(c.call("accounts", json::object()).data.size() == 2);
    auto everyone = c.loans();
    REQUIRE(everyone.ok);
    CHECK(everyone.code == "");
    REQUIRE_FALSE(everyone.data.empty());
    CHECK(everyone.data[0].contains("account"));
    // Borrow on the first person's card while the second is active.
    auto napoleon = c.call("borrow", {{"id", id}, {"account", first["id"]}});
    REQUIRE(napoleon.ok);
    for (auto& l : c.call("loans", {{"account", second["id"]}}).data) CHECK(l["workId"] != id);
    CHECK(c.call("session", json::object()).data["id"] == second["id"]);  // still active
    // The same title as audiobook is a loan of its own; twice is refused.
    auto audio = c.call("borrow", {{"id", id}, {"account", first["id"]}, {"format", "audiobook"}});
    REQUIRE(audio.ok);
    CHECK(audio.data["format"] == "audiobook");
    CHECK(c.call("borrow", {{"id", id}, {"account", first["id"]}, {"format", "audiobook"}}).code == "already_loaned");
    CHECK(c.call("return", {{"loanId", audio.data["loanId"]}, {"account", first["id"]}}).ok);
    CHECK(c.call("return", {{"loanId", napoleon.data["loanId"]}, {"account", first["id"]}}).ok);
    CHECK(c.call("switch_account", {{"id", first["id"]}}).ok);
    CHECK(c.call("logout", {{"account", second["id"]}}).ok);
    CHECK(c.call("accounts", json::object()).data.size() == 1);
    CHECK(c.call("loans", {{"account", "nobody"}}).code == "not_found");
}

TEST_CASE_FIXTURE(Fixture, "messages, fees, renew, ready reservation, contact, PIN") {
    login();
    auto msgs = c.call("messages", json::object());
    REQUIRE(msgs.ok);
    CHECK(msgs.data.size() == 3);
    CHECK(c.call("message_seen", {{"id", msgs.data[0]["id"]}}).ok);
    auto fees = c.call("fees", json::object());
    REQUIRE(fees.ok);
    CHECK(fees.data.size() == 1);
    json renewable;
    for (auto& l : c.loans().data) if (l["renewable"] == true) renewable = l;
    REQUIRE_FALSE(renewable.is_null());
    auto rn = c.call("renew", {{"loanId", renewable["loanId"]}});
    REQUIRE(rn.ok);
    REQUIRE(rn.data.size() == 1);
    CHECK(rn.data[0]["dueDate"].get<int64_t>() > renewable["dueDate"].get<int64_t>());
    CHECK(c.call("renew", {{"loanId", renewable["loanId"]}}).code == "not_renewable");  // only once
    json ready;
    for (auto& r : c.reservations().data) if (r["status"] == "ready") ready = r;
    REQUIRE_FALSE(ready.is_null());
    CHECK(ready.contains("readyUntil"));
    CHECK(c.call("convert_reservation", {{"reservationId", ready["reservationId"]}}).ok);
    CHECK(c.call("change_pin", {{"old", "9999"}, {"new", "5678"}}).code == "wrong_credentials");
    CHECK(c.call("change_pin", {{"old", "1234"}, {"new", "56a8"}}).code == "rejected");
    CHECK(c.call("change_pin", {{"old", "1234"}, {"new", "5678"}}).ok);
    auto upd = c.call("update_contact", {{"phone", ""}});
    REQUIRE(upd.ok);
    CHECK_FALSE(upd.data.contains("phone"));
    auto acct = c.account();
    REQUIRE(acct.ok);
    CHECK(acct.data.value("blueMax", 0) == 30);
    CHECK(acct.data.value("feesOutstanding", 0.0) > 0);
    CHECK(acct.data["quotas"].size() == 2);
}

TEST_CASE_FIXTURE(Fixture, "renew is all or nothing") {
    login();
    auto before = c.loans().data;
    auto r = c.call("renew", {{"loanIds", {"mock-loan-2", "mock-loan-1"}}});  // the second is not renewable
    CHECK(r.code == "not_renewable");
    CHECK(c.loans().data == before);
    CHECK(c.call("renew", {{"loanIds", {"mock-loan-2", "nope"}}}).code == "not_found");
    CHECK(c.loans().data == before);
    CHECK(c.call("renew", json::object()).code == "rejected");
}

TEST_CASE_FIXTURE(Fixture, "mock = all never touches the network") {
    fake::Server srv;
    srv.attach(c);
    login();
    c.call("login_code", {{"code", "x"}});
    c.call("loans", json::object());
    c.call("agencies", json::object());
    c.call("work", {{"id", "work-of:does-not-exist"}});
    c.call("sample", {{"id", workId()}});
    c.call("logout", json::object());
    CHECK(srv.log.empty());
}

TEST_CASE_FIXTURE(Fixture, "sample: offline file, progress, downloads, delete") {
    std::string id = workId();
    std::vector<std::pair<int64_t, int64_t>> steps;
    c.setProgress([&](int64_t done, int64_t total) {
        steps.emplace_back(done, total);
        return true;
    });
    auto r = c.call("sample", {{"id", id}});
    REQUIRE(r.ok);
    REQUIRE(steps.size() == 8);
    CHECK(steps.back().first == steps.back().second);
    CHECK(steps.front().first < steps.back().first);

    auto list = c.call("downloads", json::object());
    REQUIRE(list.ok);
    REQUIRE(list.data.size() == 1);
    CHECK(list.data[0]["kind"] == "sample");
    CHECK(list.data[0]["id"] == id);
    CHECK(list.data[0]["path"] == r.data["path"]);
    CHECK(list.data[0]["size"].get<int64_t>() > 0);
    CHECK(c.call("downloads", {{"id", "someone-else"}}).data.empty());

    steps.clear();
    CHECK(c.call("sample", {{"id", id}}).ok);
    CHECK(steps.empty());  // already on the device

    CHECK(c.call("delete_download", {{"path", "/etc/passwd"}}).code == "not_found");
    CHECK(c.call("delete_download", {{"path", dir.path + "/samples/../accounts.json"}}).code == "not_found");
    CHECK(c.call("delete_download", {{"path", r.data["path"]}}).ok);
    CHECK_FALSE(std::filesystem::exists(r.data["path"].get<std::string>()));
    CHECK(c.call("downloads", json::object()).data.empty());
    CHECK(c.call("delete_download", {{"path", r.data["path"]}}).code == "not_found");
}

TEST_CASE_FIXTURE(Fixture, "sample: the progress callback can cancel") {
    std::string id = workId();
    c.setProgress([](int64_t done, int64_t) { return done == 0; });
    auto r = c.call("sample", {{"id", id}});
    CHECK(r.code == "cancelled");
    c.setProgress({});
    CHECK(c.call("downloads", json::object()).data.empty());
    CHECK(c.call("sample", {{"id", id}}).ok);
}

TEST_CASE_FIXTURE(Fixture, "state files are private") {
    login();
    c.borrow(workId());
    for (const auto& e : std::filesystem::directory_iterator(dir.path)) {
        if (!e.is_regular_file()) continue;
        auto perms = std::filesystem::status(e.path()).permissions();
        CHECK_MESSAGE((perms & (std::filesystem::perms::group_all | std::filesystem::perms::others_all)) ==
                          std::filesystem::perms::none,
                      e.path().string());
    }
}

TEST_CASE("every registered operation is documented, and the reverse") {
    biblo::Client c(mockConfig(""));
    auto registered = biblo::detail::ClientAccess::registered(c);
    CHECK(registered.size() == biblo::operationInfo().size());
    CHECK(c.operations().size() == biblo::operationInfo().size());
    for (const auto& op : biblo::operationInfo())
        for (const auto& e : op.errors) {
            bool known = false;
            for (const auto& k : biblo::errorCodes()) known |= k.code == e;
            CHECK_MESSAGE(known, (op.name + ": " + e));
        }
}

TEST_CASE_FIXTURE(Fixture, "protected reading checks sign-in, demo mode and the active reader") {
    CHECK(c.call("read_loan", {{"loanId", "fixture"}}).code == "unauthorized");
    login();
    CHECK(c.call("read_loan", {{"loanId", "fixture"}}).code == "offline");
    CHECK(c.call("loan_reader_status", {{"reader", "fixture"}}).code == "reader_expired");
    CHECK(c.call("loan_reader_section", {{"reader", "fixture"}, {"section", 0}}).code == "reader_expired");
}
