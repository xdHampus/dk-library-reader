// Offline tests against the recorded fixtures (mock = "all").
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "biblo/biblo.h"

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } \
    } while (0)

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
    CHECK(c.call("read_loan", {{"loanId", "fixture"}}).code == "unauthorized");
    auto login = c.call("login", {{"card", "1234567890"}, {"pin", "0000"}});
    CHECK(login.ok);
    CHECK(c.signedIn());
    CHECK(c.call("read_loan", {{"loanId", "fixture"}}).code == "offline");
    CHECK(c.call("loan_reader_status", {{"reader", "fixture"}}).code == "reader_expired");
    CHECK(c.call("loan_reader_section", {{"reader", "fixture"}, {"section", 0}}).code == "reader_expired");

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

    std::string cmd = "rm -rf '" + state + "'";
    if (std::system(cmd.c_str()) != 0) std::fprintf(stderr, "could not remove %s\n", state.c_str());
    if (failures) { std::fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    std::puts("all tests passed");
    return 0;
}
