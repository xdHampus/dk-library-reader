// The login.bib.dk page handling (src/weblogin.cpp), against hand-written
// stand-ins for its pages in fixtures/. Nothing here touches the network.
#include "../src/mock.h"
#include "../src/weblogin.h"
#include "support.h"

using namespace biblo::detail::weblogin;

static std::string fixture(const std::string& name) {
    return biblo::detail::readFile(std::string(BIBLO_TEST_FIXTURES) + "/" + name);
}

TEST_CASE("findForm: the library form's action and hidden fields") {
    std::string html = fixture("login-form.html");
    REQUIRE_FALSE(html.empty());
    std::string action;
    std::vector<std::pair<std::string, std::string>> hidden;
    REQUIRE(findForm(html, action, hidden));
    CHECK(action == "/login/identityProviderCallback/borchk?state=a&b=c");
    REQUIRE(hidden.size() == 2);  // not the decoy form's, not the nameless one
    CHECK(hidden[0] == std::make_pair(std::string("agency"), std::string("746100")));
    CHECK(hidden[1] == std::make_pair(std::string("csrf_token"), std::string("t0k\"en")));
    CHECK(pageError(html) == "");
}

TEST_CASE("findForm: no library form") {
    std::string action;
    std::vector<std::pair<std::string, std::string>> hidden;
    CHECK_FALSE(findForm(fixture("login-other.html"), action, hidden));
    CHECK_FALSE(findForm("", action, hidden));
    CHECK_FALSE(findForm("borchk-login-form", action, hidden));                     // no <form
    CHECK_FALSE(findForm("<form id=\"borchk-login-form\">", action, hidden));       // no action
    CHECK(findForm("<form action=\"/x\" id=\"borchk-login-form\"", action, hidden));  // unterminated
    CHECK(action == "/x");
}

TEST_CASE("pageError: the first message on a refused sign-in") {
    CHECK(pageError(fixture("login-error.html")) == "Forkert lænerkort eller pinkode");
    CHECK(pageError("<p class=\"error\">ab</p>") == "");  // too short to be a message
    CHECK(pageError("<p>nothing</p>") == "");
}

TEST_CASE("attr and htmlDecode") {
    CHECK(attr("<input TYPE=\"hidden\" name=\"a\">", "type") == "hidden");
    CHECK(attr("<input data-name=\"x\" name=\"a\">", "name") == "a");
    CHECK(attr("<input name = \"a&amp;b\">", "name") == "a&b");
    CHECK(attr("<input name='a'>", "name") == "");  // single quotes are not used by the site
    CHECK(htmlDecode("&lt;&aring;&gt;&#39;&nbsp;") == "<å>' ");
}

TEST_CASE("absolute: redirect targets") {
    std::string base = "https://login.bib.dk/oauth/authorize?x=1";
    CHECK(absolute(base, "/login") == "https://login.bib.dk/login");
    CHECK(absolute(base, "login") == "https://login.bib.dk/oauth/login");
    CHECK(absolute(base, "https://other.dk/a") == "https://other.dk/a");
    CHECK(absolute(base, "biblo://?code=abc") == "biblo://?code=abc");
    CHECK(absolute("https://login.bib.dk", "/x") == "https://login.bib.dk/x");
}

TEST_CASE("a large page is scanned without deep recursion") {
    std::string filler(4 << 20, 'x');  // 4 MB of text: std::regex would recurse per character
    std::string html = "<html><body><p>" + filler + "</p><div class=\"alert\">Forkert pinkode</div>" +
                       "<form action=\"/post\" id=\"borchk-login-form\"><input type=\"hidden\" name=\"a\" value=\"" +
                       filler + "\"></form></body></html>";
    std::string action;
    std::vector<std::pair<std::string, std::string>> hidden;
    REQUIRE(findForm(html, action, hidden));
    CHECK(action == "/post");
    REQUIRE(hidden.size() == 1);
    CHECK(hidden[0].second.size() == filler.size());
    CHECK(pageError(html) == "Forkert pinkode");
}
