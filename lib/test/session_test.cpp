// Accounts on one device: card identity, sharing a stateDir between
// processes, demo state across switches.
#include <sys/file.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include "../src/mock.h"
#include "support.h"

using biblo::detail::readFile;
using biblo::detail::writeFileAtomic;

static size_t accountCount(biblo::Client& c) { return c.call("accounts", json::object()).data.size(); }

TEST_CASE("two CPR numbers with the same birth date are two people") {
    fake::TempDir dir;
    biblo::Client c(mockConfig(dir.path));
    auto a = c.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    auto b = c.call("login", {{"card", "0101902222"}, {"pin", "1"}});
    REQUIRE(a.ok);
    REQUIRE(b.ok);
    CHECK(a.data["id"] != b.data["id"]);
    CHECK(a.data["card"] == b.data["card"]);  // the same masked display
    CHECK(a.data["card"] == "010190-••••");
    CHECK(accountCount(c) == 2);
    auto again = c.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    CHECK(again.data["id"] == a.data["id"]);
    CHECK(accountCount(c) == 2);
    // The full card is never stored.
    CHECK(readFile(dir.path + "/accounts.json").find("0101901111") == std::string::npos);
}

TEST_CASE("the card key is per installation") {
    fake::TempDir one, two;
    {
        biblo::Client a(mockConfig(one.path)), b(mockConfig(two.path));
        a.call("login", {{"card", "0101901111"}, {"pin", "1"}});
        b.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    }
    auto hashOf = [](const std::string& d) {
        return json::parse(readFile(d + "/accounts.json"))["accounts"][0].value("cardHash", "");
    };
    CHECK(hashOf(one.path).size() == 64);
    CHECK(hashOf(one.path) != hashOf(two.path));
}

TEST_CASE("accounts saved without cardHash match on the masked card once") {
    fake::TempDir dir;
    json store{{"accounts", {{{"id", "old1"}, {"mock", true}, {"signedIn", true}, {"agencyId", "746100"},
                              {"card", "010190-••••"}, {"seed", "account.json"}, {"name", "Old"}}}},
               {"active", "old1"}};
    writeFileAtomic(dir.path + "/accounts.json", store.dump(), true);
    biblo::Client c(mockConfig(dir.path));
    auto r = c.call("login", {{"card", "0101901111"}, {"pin", "1"}});
    REQUIRE(r.ok);
    CHECK(r.data["id"] == "old1");
    json saved = json::parse(readFile(dir.path + "/accounts.json"));
    CHECK_FALSE(saved["accounts"][0].value("cardHash", "").empty());
    // Hashed now, so the twin is somebody else.
    auto twin = c.call("login", {{"card", "0101902222"}, {"pin", "1"}});
    REQUIRE(twin.ok);
    CHECK(twin.data["id"] != "old1");
}

TEST_CASE("a long-running client sees other processes' sign-ins and keeps them") {
    fake::TempDir dir;
    biblo::Client server(mockConfig(dir.path));
    CHECK(accountCount(server) == 0);
    {
        biblo::Client terminal(mockConfig(dir.path));
        REQUIRE(terminal.call("login", {{"card", "1111111111"}, {"pin", "1"}}).ok);
    }
    CHECK(accountCount(server) == 1);
    CHECK(server.signedIn());
    {
        biblo::Client terminal(mockConfig(dir.path));
        REQUIRE(terminal.call("login", {{"card", "2222222222"}, {"pin", "1"}}).ok);
    }
    // A save of its own must not write the old one-account store back.
    REQUIRE(server.call("set_agency", {{"agency", "746100"}}).ok);
    biblo::Client fresh(mockConfig(dir.path));
    CHECK(accountCount(fresh) == 2);
    // A sign-out elsewhere is not undone by this client's next save.
    auto people = fresh.call("accounts", json::object()).data;
    REQUIRE(fresh.call("logout", {{"account", people[0]["id"]}}).ok);
    REQUIRE(server.call("set_agency", {{"agency", "746100"}}).ok);
    biblo::Client last(mockConfig(dir.path));
    CHECK(accountCount(last) == 1);
}

TEST_CASE("FileLock excludes other processes") {
    fake::TempDir dir;
    std::string path = dir.path + "/accounts.lock";
    biblo::detail::FileLock lock(path);
    pid_t pid = ::fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        int fd = ::open(path.c_str(), O_RDWR);
        int rc = ::flock(fd, LOCK_EX | LOCK_NB);
        ::_exit(rc == -1 && errno == EWOULDBLOCK ? 0 : 1);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
}

TEST_CASE("demo patrons keep their state across switches without a stateDir") {
    biblo::Client c(mockConfig(""));
    auto first = c.call("login", {{"card", "1111111111"}, {"pin", "1"}}).data;
    auto msgs = c.call("messages", json::object()).data;
    REQUIRE_FALSE(msgs.empty());
    REQUIRE(c.call("delete_messages", {{"ids", {msgs[0]["id"]}}}).ok);
    REQUIRE(c.call("login", {{"card", "2222222222"}, {"pin", "1"}}).ok);
    REQUIRE(c.call("switch_account", {{"id", first["id"]}}).ok);
    CHECK(c.call("messages", json::object()).data.size() == msgs.size() - 1);
}

TEST_CASE("demo and live accounts never mix") {
    fake::TempDir dir;
    {
        biblo::Client demo(mockConfig(dir.path));
        REQUIRE(demo.call("login", {{"card", "1111111111"}, {"pin", "1"}}).ok);
    }
    biblo::Client live(liveConfig(dir.path));
    fake::Server srv;
    srv.attach(live);
    CHECK_FALSE(live.signedIn());
    CHECK(accountCount(live) == 0);
}
