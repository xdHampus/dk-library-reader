// Internal: hooks into a Client for the tests. Not part of the public API.
#pragma once
#include "biblo/biblo.h"
#include "http.h"

namespace biblo::detail {

struct ClientAccess {
    // Send every API request (including v1/auth/*) through `t` instead of
    // the network. Sign-in via login.bib.dk (weblogin.cpp) is not covered.
    static void setTransport(Client& c, Transport t);
    // Fetch sample files through `d` instead of the network.
    static void setDownloader(Client& c, std::function<std::string(const std::string& url, std::string& body)> d);
    // Names of the operations registered in the Client, documented or not.
    static std::vector<std::string> registered(const Client& c);
};

}  // namespace biblo::detail
