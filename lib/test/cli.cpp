// biblo-cli: call any libbiblo operation from a shell and print the JSON.
//
//   biblo-cli [options] <operation> ['{"json":"args"}']
//     --mock all|account    answer from the fixtures (see biblo.h)
//     --mock-dir DIR        fixture directory (default: $BIBLO_MOCK_DIR)
//     --state DIR           session and mock state (default: $BIBLO_STATE or memory)
//     --agency ID           library, e.g. 746100 (Odense)
//     --record              save live catalogue responses into the fixture directory
//     --list                list the operations
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iostream>

#include "biblo/biblo.h"

int main(int argc, char** argv) {
    biblo::Config cfg;
    if (const char* d = std::getenv("BIBLO_MOCK_DIR")) cfg.mockDir = d;
    if (const char* d = std::getenv("BIBLO_STATE")) cfg.stateDir = d;
    if (const char* d = std::getenv("BIBLO_MOCK")) cfg.mock = d;
    std::string op, args = "{}";
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--mock") cfg.mock = next();
        else if (a == "--mock-dir") cfg.mockDir = next();
        else if (a == "--state") cfg.stateDir = next();
        else if (a == "--agency") cfg.agencyId = next();
        else if (a == "--record") cfg.record = true;
        else if (a == "--list") list = true;
        else if (op.empty()) op = a;
        else args = a;
    }
    biblo::Client client(cfg);
    if (list || op.empty()) {
        for (const auto& o : client.operations()) std::cout << o << "\n";
        return op.empty() && !list ? 2 : 0;
    }
    auto j = biblo::json::parse(args, nullptr, false);
    if (j.is_discarded()) { std::cerr << "arguments are not JSON\n"; return 2; }
    // login without card/pin arguments reads BIBLO_CARD and BIBLO_PIN (or a
    // pipe named by BIBLO_PIN_FILE), so a PIN never lands in argv or history.
    // change_pin without arguments reads the PINs from pipes named by
    // BIBLO_OLD_PIN_FILE and BIBLO_NEW_PIN_FILE, for the same reason.
    if (op == "change_pin" && !j.contains("old")) {
        auto readPipe = [](const char* var) {
            std::string v;
            if (const char* f = std::getenv(var)) { std::ifstream in(f); std::getline(in, v); }
            while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
            return v;
        };
        j["old"] = readPipe("BIBLO_OLD_PIN_FILE");
        j["new"] = readPipe("BIBLO_NEW_PIN_FILE");
    }
    if (op == "login" && !j.contains("card")) {
        if (const char* c = std::getenv("BIBLO_CARD")) j["card"] = c;
        std::string pin;
        if (const char* p = std::getenv("BIBLO_PIN")) pin = p;
        else if (const char* f = std::getenv("BIBLO_PIN_FILE")) {
            std::ifstream in(f);
            std::getline(in, pin);
        }
        while (!pin.empty() && std::isspace(static_cast<unsigned char>(pin.back()))) pin.pop_back();
        j["pin"] = pin;
    }
    auto r = client.call(op, j);
    biblo::json out{{"ok", r.ok}, {"status", r.status}};
    if (!r.ok) { out["code"] = r.code; out["error"] = r.error; }
    else out["data"] = r.data;
    std::cout << out.dump(2) << "\n";
    return r.ok ? 0 : 1;
}
