# biblo.koplugin

Browse and borrow from [Biblo](https://biblo.dk), the Danish public libraries'
e-book and audiobook service (formerly eReolen), without leaving KOReader.

|  |  |
|---|---|
| ![Front page](docs/screenshots/front-page.png) | ![Categories](docs/screenshots/categories.png) |
| The front page, with the same editorial shelves the Biblo app shows. | A curated category, shelf by shelf. |
| ![Search results](docs/screenshots/search-results.png) | ![Title](docs/screenshots/title.png) |
| Search results, cover-first. | A title: blurb, formats, where you stand with it, and related lists. |
| ![Loans](docs/screenshots/loans.png) | ![Account](docs/screenshots/account.png) |
| Everyone's loans on a shared device, each with whose it is. | The people on the device, the active card and its quota. |
| ![Whose card](docs/screenshots/household.png) | |
| Borrowing on a shared device: whose card? | |

<sub>Screenshots from the KOReader 2026.07.1 desktop emulator at Kobo Libra 2
geometry, offline against the recorded sample data (`BIBLO_MOCK=all`), signed
in to the sample patron. On a greyscale e-reader the covers are, of course,
grey. The loans, account and borrow screens show a household of two.</sub>

## Status: what is real and what is simulated

eReolen stopped lending in November 2026 and its API went with it; this is the
port to Biblo's API (`api.detdigitalefolkebibliotek.dk`).

- **Real:** the catalogue. The front page, the "always available" page, the
  categories, search, suggestions, title pages and related lists (more by the
  author, the series, recommendations) all come live from Biblo, signed out.
- **Simulated, for now:**
  - **Signing in.** Biblo signs in through a login.bib.dk web page, which the
    library does not drive yet. By default the plugin runs in *test mode*: any
    card number and PIN open a local sample account.
  - **Borrowing, returning and reserving.** These act on that sample account and
    behave like the real thing (quotas, due dates, already-on-loan, always
    available titles not counting), but nothing reaches the library.
  - **Reading.** There is no download. Biblo delivers books encrypted for its
    own reader, which this plugin does not open, so a loan's **Read** button
    says so and points you to the Biblo app.

The mode is the `biblo_mock` setting: `"account"` (the default: live catalogue,
sample account), `"all"` (everything from the bundled snapshot, fully offline)
or `""` (live throughout, which today means browse only). The `BIBLO_MOCK`
environment variable overrides it.

## What it does

- **Browse** the library's front page and the page of titles that are always
  available (they never count toward your loans), switched with the star in
  the title bar.
- **Search** the catalogue, with suggestions, and browse the curated categories.
- **Titles** show the blurb, formats, year, language, publisher and series,
  whether you can borrow or reserve it, and links to more by the author, the
  rest of the series and what other readers borrowed.
- **Borrow**, **return early**, **reserve** and keep a **want-to-read** list.
- **A shared device**: several people can each sign in with their own card.
  Loans and reservations show everyone's, marked with whose; borrowing asks
  whose card to use; the Account tab switches between people without a PIN.
  With one person signed in nothing of this shows.
- **Account**: loans with due dates, reservations, want-to-read, your loan
  quota, and the library you belong to (any of the 101 Danish public libraries).
- Every list switches between a cover grid and a denser list from the title bar.

## Install

The plugin ships a compiled Lua C module, so take the build for the machine that
will run it. From the repository root:

**Kobo**

```sh
nix build .#kobo
scp -r result/biblo.koplugin kobo:/mnt/onboard/.adds/koreader/plugins/
```

**Desktop**

```sh
nix build .#koplugin
cp -rL result/biblo.koplugin ~/.config/koreader/plugins/
```

Then restart KOReader and open the main menu → the search tab → **Biblo**.

## How it is put together

The Lua here is the interface. Everything that talks to Biblo lives in
[libbiblo](../lib), the C++ library shared with the Kindle app, loaded here as
`lib/libbiblo_lua.so` (the only place KOReader's plugin loader looks for a C
module). The binding is one generic call: `biblo.call("search", {query = …})`
returns the library's normalized JSON as Lua tables, so a new operation in the
library needs no binding work. `bibloapi.lua` is the only file that touches it.

The plugin also carries `mock/`, the recorded catalogue snapshot and the sample
patron, which test mode and the screenshots run on.

## Screenshots

```sh
nix build .#koplugin
koreader/tools/screenshots.sh shots/ result front-page=frontpage search-results=search:orwell
```

Each `name=demo` pair is one emulator run with `BIBLO_DEMO=demo`, which opens a
screen at startup: `frontpage`, `always`, `categories`, `category:<n>`,
`search:<query>`, `title:<workId>`, `mytitle:<workId>` (signed in),
`loans`, `reservations`, `favorites`, `account` or `signin`.

## Known gaps

- Real sign-in, real borrowing and reading, as above.
- Cover images come from the network even in fully offline mode.
- Reservations can't change pickup or expiry; there is no loan history.

## License

GPL-3.0. See [LICENSE](LICENSE).
