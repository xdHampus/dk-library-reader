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

Every operation, with its arguments, result shape and error codes, is in
[`docs/operations.md`](docs/operations.md). That file is generated from
`src/operations.cpp` and the shapes in `biblo.h` (`biblo-cli --markdown
include/biblo/biblo.h > docs/operations.md`); a test fails when it is out of
date. `biblo-cli --list` prints the operation names.

Several people can be signed in at once (one device, one household): patron
operations take an optional `account`, and `loans` / `reservations` without
one return everyone's, each tagged with `account: {id, name}`. If some
accounts cannot be loaded, the others' items still come back, with
`ok = true`, `code = "partial"` and `error` naming who is missing.

A `Client` is single-threaded and blocking: one per thread. Clients in
several processes can share a `stateDir` (the KOReader plugin and
`biblo-mcp`, say): `accounts.json` is reloaded when it changes and written
under a lock.

`borrow`, `reserve` and `sample` act on the e-book edition; pass
`format: "audiobook"` for the audiobook. A title can be on loan as both.

## What is real and what is mocked

| | Status |
|---|---|
| Catalogue: libraries, front page, categories, search, suggestions, filters, titles, related lists | **Live.** Works signed out with the app's headers and key. |
| Sign-in | **Live.** `login` (card + PIN) walks login.bib.dk's library form the way a browser would (src/weblogin.cpp): authorize URL, the form, the post, the redirects, until `biblo://?code=`; the code goes to Biblo's `v1/auth/login` for tokens. `login_url` / `login_code` remain for a front end with a browser. The PIN is never stored. |
| Account, loans, reservations, want to read, messages, fees, contact details, PIN | **Live**, tested against a real Odense account (Bearer token, refresh on expiry and on 401). Not yet run live: renew, cancel a reservation, reserve a title that is out, delete messages. |
| Borrow | **Live** (tested). Creating a loan needs no keys. |
| Return | **Not possible** in Biblo: loans end by themselves (the return endpoint is Mit Biblo's). Demo patrons can return. |
| Samples | **Live.** E-book samples are plain EPUBs, audiobook samples plain MP3s, both fetched anonymously. |
| Reading an e-book loan | Experimental EPUB support in the Kindle app and KOReader. See [protected reading](#protected-reading). |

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

## Protected reading

libbiblo reads the provider API key from `BIBLO_WDB_API_KEY`, falling back
to `wdb-api-key` in the app's state directory if the variable is unset
or empty. KOReader release ZIPs with the installer layout place that file in
`settings/biblo/` when extracted into KOReader. For v0.4.0, local builds and
the native Kindle preview, configure one of those two sources yourself.

Live loan downloads and online rechecks require the provider key. If it is
missing, the reader reports “The Biblo reader connection isn't configured.”
An existing download can open offline until it needs an online recheck.
An online reading session expires after 15 minutes or at the confirmed loan
expiry, whichever comes first.

Use **Download** on an active loan to keep an encrypted offline copy, then
**Read** to open it or the trash button to remove it. Copies are stored by
account and loan. At the last confirmed due date the reader locks the copy.
Checking with Biblo can unlock it after a renewal or remove it if Biblo
confirms the loan has ended. Signing out removes that account's saved loans
and software key.

## Build and test

From the repo root:

```sh
nix develop
cmake -S lib -B build/lib -DBIBLO_LUA=ON -DBIBLO_LUA_LINK=OFF -DLUA_INCLUDE_DIR=$LUA_INCLUDE_DIR
cmake --build build/lib -j8
(cd build/lib && ctest)                     # offline: unit tests, mock and fake-API tests, docs check
build/lib/biblo-cli --agency 746100 search '{"query":"orwell"}'
```

Re-record the offline snapshot by running the CLI live with `--record
--mock-dir lib/mock`: every successful catalogue GET is saved, one file per
request.

`cross/ereader` cross-builds `libbiblo_lua.so` for Kobo e-readers and for
KOReader on jailbroken Kindles (`kindlehf` and `kindlepw2`); `cross/kobo` has the standalone
Kobo build script and QEMU smoke test.

## Speed

What an e-reader waits on is round trips, not bytes, so:

- Every thread keeps its connections, TLS sessions and DNS answers between
  requests (a libcurl share per thread). A handshake per request used to be
  most of the front page's loading time.
- A page's shelves (a dozen requests) are fetched side by side.
- Anonymous answers are cached in memory for ten minutes. Content pages (the
  front page, its shelves, the categories) are also kept on disk under
  `<stateDir>/cache` for up to a week. They are shown from disk at once, and
  a copy more than ten minutes old is fetched again in the background for next
  time. Biblo's server can take seconds over a shelf nobody has asked for in a
  while.
- Signed-in answers are remembered for a minute per account and forgotten on
  any change (borrow, renew, ...). The screens that need several (My Loans,
  the account, a title) ask for all of them side by side first.
- `prefetch` downloads cover images in the background, several at a time, for
  front ends whose UI thread cannot wait on the network (KOReader).

`BIBLO_HTTP_TRACE=1` prints each API request and how long it took to stderr.

## Notes on the API

The reverse-engineered reference (endpoints, DTOs, auth flow, what works
signed out) is [`docs/api.md`](../docs/api.md).

## License

MIT, see [LICENSE](LICENSE). The version is kept in [VERSION](VERSION).
