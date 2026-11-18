// Shared configuration for the test cases.
#pragma once
#include <doctest/doctest.h>

#include "biblo/biblo.h"
#include "fake.h"

using biblo::json;

// Offline: the recorded catalogue and the demo patrons.
inline biblo::Config mockConfig(const std::string& state) {
    biblo::Config cfg;
    cfg.mock = "all";
    cfg.mockDir = BIBLO_MOCK_DIR;
    cfg.stateDir = state;
    cfg.agencyId = "746100";
    return cfg;
}

// Live mode; attach a fake::Server before the first call.
inline biblo::Config liveConfig(const std::string& state) {
    biblo::Config cfg;
    cfg.baseUrl = "https://api.invalid/";
    cfg.stateDir = state;
    cfg.agencyId = "746100";
    return cfg;
}

// A signed-in patron on the fake server: login_code -> tokens, and an account.
inline void patronRoutes(fake::Server& srv) {
    srv.on("POST v1/auth/login", fake::tokens("A1", "R1"));
    srv.on("GET v1/agencies/746100/account", json{{"data", {{"name", "Test Reader"}}}});
}
