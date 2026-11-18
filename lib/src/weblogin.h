// Internal: sign in at login.bib.dk (Adgangsplatformen) without a browser.
//
// The Biblo app opens the OAuth authorize URL in a browser, where the patron
// types card number and PIN into login.bib.dk's library form; the page then
// redirects to biblo://?code=... . E-readers have no browser, so this walks
// the same pages with a cookie jar: authorize -> /login -> post the form ->
// follow redirects until the biblo:// one, and returns its code.
#pragma once
#include <string>

namespace biblo::detail {

struct WebLoginResult {
    bool ok = false;
    std::string code;     // the authorization code, when ok
    std::string error;    // human-readable, when not
    std::string kind;     // "credentials", "network", "unexpected"
};

WebLoginResult webLogin(const std::string& authorizeUrl, const std::string& card, const std::string& pin,
                        const std::string& caBundle, const std::string& userAgent);

}  // namespace biblo::detail
