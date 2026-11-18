# biblo-ereader

Borrow from [Biblo](https://biblo.dk), the Danish public libraries' e-book
service, on e-readers. Biblo replaced eReolen in November 2026; this repo
replaces the three eReolen projects that came before it (the wrapper, the
KOReader plugin and the Kindle port), with their history kept.

| Part | What it is |
|---|---|
| [`lib/`](lib/README.md) | **libbiblo**, a C++ client for Biblo's API. `libbiblo.so` for C++, `libbiblo_lua.so` for Lua. |
| [`koreader/`](koreader/README.md) | **biblo.koplugin**, a KOReader plugin. Desktop, Kobo and Kindle (KOReader) builds. |
| [`kindle/`](kindle/README.md) | **Biblo for Kindle**, a native GTK 2 app for jailbroken Kindles (desktop preview so far). |
| [`mcp/`](mcp/README.md) | **biblo-mcp**, an MCP server so an assistant can search, check loans and borrow (`nix run .#mcp`). |
| [`docs/api.md`](docs/api.md) | The reverse-engineered API reference. |

KOReader (Kobo Libra) on the left, Kindle (Paperwhite 5) on the right:

![Front page](docs/compare/front-page.png)
![Search](docs/compare/search-results.png)
![Search filters](docs/compare/filters.png)
![Title on loan](docs/compare/title.png)
![Loans](docs/compare/loans.png)
![Reservations](docs/compare/reservations.png)
![Borrowing on a shared device](docs/compare/household.png)
![Messages](docs/compare/messages.png)
![Account](docs/compare/account.png)
![Settings](docs/compare/settings.png)

Both apps speak Danish and English: they follow the device's language, and
Settings can choose one. Danish wording follows the Biblo app's own
(Lån, Reservér, Huskeliste, Udgaver). In Danish:

![Forside](docs/compare/da/front-page.png)
![Lån](docs/compare/da/loans.png)

## Status

- **Browsing is real**: libraries, the front page, categories, search, titles
  and "more by the author" lists come live from Biblo, signed out.
- **Sign-in is real.** Card number and PIN go through login.bib.dk's library
  form, as in the Biblo app, and the account is your real one: loans,
  reservations, want-to-read and loan quotas, live.
- **Borrowing is real; returning doesn't exist.** Creating a loan needs no
  keys (only opening the book does), so Borrow and borrowing a ready
  reservation are the real thing, tested on a real account. Reading still
  happens in the Biblo app. Biblo has no early return at all: e-book loans end
  by themselves (the API refuses returns from the Biblo app type), so live
  mode shows no Return. Demo patrons (`BIBLO_MOCK=account`) can also return.
- **Shared devices**: several people can sign in on one e-reader. Lists show
  everyone's loans with whose they are, borrowing asks whose card, and
  switching person needs no PIN. One person signed in looks as before.
- **What Biblo's own app has, for e-books:** free samples (a plain EPUB, which
  KOReader opens and reads; the Kindle app converts it when a converter is
  installed), reservations split into ready and in queue, the loan quota with
  "How loans work", an e-books-only search filter plus Biblo's other filters
  and recent searches, messages from the library, editions with full details,
  renewing loans, unpaid fees, and settings (contact details and reminders,
  change PIN, change library, help). The physical-library parts of DDF's apps
  (pickup branches, events, opening hours) are left out.
- **Reading a loan is not implemented** (samples are the exception).
- **Devices**: the plugin builds for Kobo (`nix build .#kobo`) and for KOReader
  on jailbroken Kindles of the PW2 family, firmware 5.16.2 and below
  (`nix build .#kindlepw2`, not yet tried on a device with Biblo). The Kindle app runs
  as a desktop preview; its device build is still to do.

## Build

```sh
nix develop                       # compilers, libcpr, LuaJIT headers, GTK 2, Xvfb
nix build .#koplugin              # the plugin for desktop KOReader
nix build .#kobo                  # the plugin for a Kobo
nix build .#kindlepw2             # the plugin for KOReader on a Kindle
kindle/tools/preview.sh           # the Kindle app at Paperwhite size under Xvfb
koreader/tools/screenshots.sh     # regenerate the KOReader screenshots
```

Everything runs offline with `BIBLO_MOCK=all`, against catalogue responses
recorded in `lib/mock/`.

