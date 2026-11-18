// Identifiers of the Biblo Android app (dk.detdigitalefolkebibliotek.biblo
// 1.3.1), from its biblioApplication class. They ship in every copy of the
// APK and identify the app, not a user. The server rejects requests without
// the API key and the x-app headers.
#pragma once

namespace biblo::detail {
inline constexpr const char* kApiKey = "wnFOwN6DkmQazm_jiahemlIVgWuQ-fgtNSfBRNdun6w";
inline constexpr const char* kAppHeader = "Android/1.3.1";
inline constexpr const char* kAppType = "biblo";
// OAuth client for login.bib.dk (Adgangsplatformen). The secret is only sent
// as HTTP Basic credentials to the Biblo backend's v1/auth/* endpoints.
inline constexpr const char* kClientId = "204936c7-d008-4d90-884b-0134a9918c3d";
inline constexpr const char* kClientSecret = "d3fc019530c7d52b05ec0223ab3a67077fcecc57117d205e9005fba93525abf7";
inline constexpr const char* kRedirectUri = "biblo://";
inline constexpr const char* kLoginBase = "https://login.bib.dk";
}  // namespace biblo::detail
