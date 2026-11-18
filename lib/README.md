# libbiblo

A C++17 client for the API behind [Biblo](https://biblo.dk), the Danish public
libraries' e-book and audiobook app (`api.detdigitalefolkebibliotek.dk`). It
replaced eReolen in November 2026; this library replaced the old eReolen
wrapper the same month.

Two artefacts from one set of sources:

- **`libbiblo.so`**: the C++ API (`include/biblo/biblo.h`). The Kindle app links it.
- **`libbiblo_lua.so`**: a Lua 5.1 / LuaJIT C module, `require("libbiblo_lua")`,
  for the KOReader plugin. It needs Lua headers only; the host supplies the symbols.

## The idea

Every operation goes through one call, `Client::call(name, args)`, and returns
a `Result` whose `data` is **normalized JSON**: a small set of shapes (Work,
Page, Shelf, Loan, Reservation, Account, Agency) documented at the top of
`biblo.h`. Neither front end ever sees the raw API, so when Biblo changes a
field, `src/normalize.cpp` is the only place to fix. The Lua module is
therefore generic: JSON crosses as Lua tables and new operations need no
binding code.

```lua
local biblo = require("libbiblo_lua")
biblo.configure{ agency = "746100", state_dir = "/tmp/biblo", mock = "account", mock_dir = "mock" }
local r = biblo.call("search", { query = "orwell" })
for _, w in ipairs(r.data.items) do print(w.title, w.creator, w.format) end
```

```cpp
biblo::Config cfg;
cfg.agencyId = "746100";
biblo::Client c(cfg);
auto r = c.search("orwell");
for (auto& w : r.data["items"]) std::cout << w["title"] << "\n";
```

Operations: `session`, `set_agency`, `login`, `login_url`, `login_code`,
`logout`, `agencies`, `agency`, `front_page`, `always_loanable`, `page`,
`categories`, `category`, `search`, `suggest`, `work`, `related`, `account`,
`loans`, `reservations`, `favorites`, `borrow`, `return`, `reserve`,
`cancel_reservation`, `favorite`, `mock_reset`. `biblo-cli --list` prints them;
`src/client.cpp` (`registerOps`) is the reference for their arguments.

## What is real and what is mocked

| | Status |
|---|---|
| Catalogue: libraries, front page, categories, search, titles, related lists | **Live.** Works signed out with the app's headers and key. |
| Sign-in | The real flow is login.bib.dk OAuth: `login_url` gives the page, `login_code` exchanges the code the page redirects with. That needs a browser, which e-readers lack, so the front ends use the card+PIN `login`, which **only the mock implements** for now. |
| Account, loans, reservations, favourites | Live code paths exist (Bearer token, refresh on expiry and on 401). Untested against the server because nobody can sign in yet. |
| Borrow, return | **Mock only.** A real checkout returns the book's content key wrapped to a key pair the client generates; this library does not implement that. |

Mock modes (`Config::mock`, `BIBLO_MOCK` in the tools):

- `all`: fully offline. Catalogue requests are answered from `mock/api/`,
  responses recorded from the live API; anything not recorded fails with
  code `offline`.
- `account`: live catalogue, demo patron.
- empty: everything live.

The demo patron starts from `mock/account.json` (4 loans, 1 reservation,
2 favourites) and keeps its state in `<stateDir>/mock-account.json`.
Borrowing respects the quota (always-available titles don't count),
refuses duplicates and consumes a matching reservation.

## Build and test

From the repo root:

```sh
nix develop
cmake -S lib -B build/lib -DBIBLO_LUA=ON -DBIBLO_LUA_LINK=OFF -DLUA_INCLUDE_DIR=$LUA_INCLUDE_DIR
cmake --build build/lib -j8
build/lib/biblo-test                       # offline, against mock/
build/lib/biblo-cli --agency 746100 search '{"query":"orwell"}'
```

Re-record the offline snapshot by running the CLI live with `--record
--mock-dir lib/mock`: every successful catalogue GET is saved, one file per
request.

`cross/kobo` cross-builds `libbiblo_lua.so` for Kobo e-readers.

## Notes on the API

The reverse-engineered reference (endpoints, DTOs, auth flow, what works
signed out) is [`docs/api.md`](../docs/api.md). The app identifiers in `src/appid.h`
(API key, OAuth client) are constants shipped in every copy of the Biblo APK.
