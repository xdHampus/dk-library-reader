// Internal: sign in at login.bib.dk (Adgangsplatformen) without a browser.
//
// The Biblo app opens the OAuth authorize URL in a browser, where the patron
// types card number and PIN into login.bib.dk's library form; the page then
// redirects to biblo://?code=... . E-readers have no browser, so this walks
// the same pages with a cookie jar: authorize -> /login -> post the form ->
// follow redirects until the biblo:// one, and returns its code.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace biblo::detail {

struct WebLoginResult {
    bool ok = false;
    std::string code;     // the authorization code, when ok
    std::string error;    // human-readable, when not
    std::string kind;     // "credentials", "network", "unexpected"
};

WebLoginResult webLogin(const std::string& authorizeUrl, const std::string& card, const std::string& pin,
                        const std::string& caBundle, const std::string& userAgent);

// The HTML handling the walk relies on, exposed for the tests.
namespace weblogin {

// A redirect's Location resolved against the URL it came from.
std::string absolute(const std::string& base, const std::string& location);
// The entities login.bib.dk uses (&amp; &quot; &#39; &lt; &gt; &aelig; &oslash; &aring; &nbsp;).
std::string htmlDecode(std::string s);
// A double-quoted attribute of one tag, decoded; "" when absent. Case-insensitive name.
std::string attr(const std::string& tag, const std::string& name);
// The library form (the one marked borchk-login-form): its action and hidden fields.
bool findForm(const std::string& html, std::string& action,
              std::vector<std::pair<std::string, std::string>>& hidden);
// The first error message in the page (an element with an error/inValid/alert class).
std::string pageError(const std::string& html);

}  // namespace weblogin

}  // namespace biblo::detail
