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

Operations: `session`, `accounts`, `switch_account`, `set_agency`, `login`,
`login_url`, `login_code`, `logout`, `agencies`, `agency`, `front_page`,
`always_loanable`, `page`, `categories`, `category`, `search`, `suggest`,
`facets`, `recent_searches`, `work`, `related`, `sample`, `account`, `loans`,
`reservations`, `favorites`, `borrow`, `return`, `reserve`, `read_loan`,
`cancel_reservation`, `convert_reservation`, `renew`, `favorite`,
`update_contact`, `change_pin`, `messages`, `message_seen`, `delete_messages`,
`fees`, `help`, `mock_reset`. `biblo-cli --list` prints them; `src/client.cpp`
(`registerOps`) is the reference for their arguments.

Several people can be signed in at once (one device, one household): patron
operations take an optional `account`, and `loans` / `reservations` without
one return everyone's, each tagged with `account: {id, name}`.

`borrow`, `reserve` and `sample` act on the e-book edition; pass
`format: "audiobook"` for the audiobook. A title can be on loan as both.

`read_loan` takes `{loanId, account?}` for an active e-book loan and returns
an in-process reader ID, section count and expiry. The UI requests a text
section with `loan_reader_section`, checks `loan_reader_status` while it is
visible, and calls `close_loan_reader` on exit. No file, signed URL or content
key is returned. See the [reader setup notes](../README.md#status).

## What is real and what is mocked

| | Status |
|---|---|
| Catalogue: libraries, front page, categories, search, suggestions, filters, titles, related lists | **Live.** Works signed out with the app's headers and key. |
| Sign-in | **Live.** `login` (card + PIN) walks login.bib.dk's library form the way a browser would (src/weblogin.cpp): authorize URL, the form, the post, the redirects, until `biblo://?code=`; the code goes to Biblo's `v1/auth/login` for tokens. `login_url` / `login_code` remain for a front end with a browser. The PIN is never stored. |
| Account, loans, reservations, want to read, messages, fees, contact details, PIN | **Live**, tested against a real Odense account (Bearer token, refresh on expiry and on 401). Not yet run live: renew, cancel a reservation, reserve a title that is out, delete messages. |
| Borrow | **Live** (tested). Creating a loan needs no keys. |
| Return | **Not possible** in Biblo: loans end by themselves (the return endpoint is Mit Biblo's). Demo patrons can return. |
| Samples | **Live.** E-book samples are plain EPUBs, audiobook samples plain MP3s, both fetched anonymously. |
| Reading an e-book loan | **Experimental.** The EPUB processing is tested with generated fixtures; live delivery still needs a test with an existing loan. |
| Listening to an audiobook loan | **Not implemented.** |

Mock modes (`Config::mock`, `BIBLO_MOCK` in the tools):

- `all`: fully offline. Catalogue requests are answered from `mock/api/`,
  responses recorded from the live API; anything not recorded fails with
  code `offline`.
- `account`: live catalogue, demo patron.
- empty (or `live`): everything live. `session` reports `canReturn: false`.

Demo patrons start from `mock/account.json` (4 loans, 1 reservation,
2 favourites) and `mock/account-2.json` (a second household member), each
keeping its state in `<stateDir>/mock-account-<id>.json`.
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
