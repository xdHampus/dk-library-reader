// Internal access to Client for the Lua worker and tests.
#pragma once
#include "biblo/biblo.h"
#include "http.h"

namespace biblo::detail {

struct ClientAccess {
    // Execute one phase against the current main client under its mutex.
    using MainCall = std::function<Result(const std::function<Result(Client&)>&)>;
    // The provider transfer runs on the calling thread, outside MainCall.
    static Result downloadLoan(const MainCall& main, const json& args, const Progress& progress);

    // Send every API request (including v1/auth/*) through `t` instead of
    // the network. Sign-in via login.bib.dk (weblogin.cpp) is not covered.
    static void setTransport(Client& c, Transport t);
    // Fetch sample files through `d` instead of the network.
    static void setDownloader(Client& c, std::function<std::string(const std::string& url, std::string& body)> d);
    // Names of the operations registered in the Client, documented or not.
    static std::vector<std::string> registered(const Client& c);
};

}  // namespace biblo::detail
