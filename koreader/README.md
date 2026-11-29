# biblo.koplugin

Browse and borrow from [Biblo](https://biblo.dk), the Danish public libraries'
e-book and audiobook service (formerly eReolen), without leaving KOReader.

|  |  |
|---|---|
| ![Front page](docs/screenshots/front-page.png) | ![Categories](docs/screenshots/categories.png) |
| The front page: the Biblo app's shelves, covers at one height and their own width. | The curated categories as tiles, like the app. |
| ![Search results](docs/screenshots/search-results.png) | ![Filters](docs/screenshots/filters.png) |
| Search results, cover-first, e-books only by default. | Biblo's own filters as chips, with Clear and Show results. |
| ![Title](docs/screenshots/title.png) | ![Sample](docs/screenshots/sample.png) |
| A title: cover, formats, where you stand, the actions and the key facts; "More about this book" has the rest. | A free sample opens as a real book in KOReader's reader. |
| ![Loans](docs/screenshots/loans.png) | ![Reservations](docs/screenshots/reservations.png) |
| Everyone's loans on a shared device, with expiry, Renew and the fee notice. | Ready to borrow first (with the deadline), then the queue. |
| ![Account](docs/screenshots/account.png) | ![Messages](docs/screenshots/messages.png) |
| Card, quota as borrowed / left, your shelf, and who is reading. | Messages from the library. |
| ![Settings](docs/screenshots/settings.png) | ![Whose card](docs/screenshots/household.png) |
| Your details and reminders, PIN, library, help. | Borrowing on a shared device: whose card? (a bottom sheet) |
| ![Editions](docs/screenshots/editions.png) | ![How loans work](docs/screenshots/how-loans-work.png) |
| Every edition of a title, each with its details. | "How loans work", with your card's numbers. |
| ![Sign in](docs/screenshots/sign-in.png) | ![Suggestions](docs/screenshots/search-suggestions.png) |
| Signed out: pick your library and sign in. | Suggestions as you type: authors, subjects, titles. |
| ![More about a title](docs/screenshots/title-more.png) | ![Library search](docs/screenshots/library-search.png) |
| More about a title: the whole blurb, details, editions and related lists. | Choosing a library: "ode" finds Odense, by name or town. |
| ![Sample downloading](docs/screenshots/sample-downloading.png) | ![Sample downloaded](docs/screenshots/sample-downloaded.png) |
| A sample downloading: the button fills as it comes. | A saved sample, with a button to remove it. |
| ![Downloads](docs/screenshots/downloads.png) | |
| Settings › Downloads: the files saved on this device. | |

The screens are the plugin's own, not KOReader's file-browser menus: a small
UI kit (`biblokit.lua`) paints them with the Kindle app's layout, type scale,
hairlines, rounded buttons and stroked icons, so both apps look alike. Text
entry (search, sign-in, PIN) uses KOReader's keyboard dialogs.

<sub>Screenshots from the KOReader 2026.07.1 desktop emulator at Kobo Libra 2
geometry, offline against the recorded sample data (`BIBLO_MOCK=all`), signed
in to the sample patron. On a greyscale e-reader the covers are, of course,
grey. The loans, account and borrow screens show a household of two.
Sample covers and pages come from the network.</sub>

På dansk:

| | |
|---|---|
| ![Lån](docs/screenshots/da/loans.png) | ![Konto](docs/screenshots/da/account.png) |
| Lån på en delt enhed. | Konto med kvoter og beskeder. |

## Status: what is real and what is simulated

eReolen stopped lending in November 2026 and its API went with it; this is the
port to Biblo's API (`api.detdigitalefolkebibliotek.dk`).

- **Real:** the catalogue. The front page, the "always available" page, the
  categories, search, suggestions, title pages and related lists (more by the
  author, the series, recommendations) all come live from Biblo, signed out.
- **Real:** signing in. Card number and PIN go through login.bib.dk's library
  form, as in the Biblo app (the PIN is not stored, only the session), and
  your loans, reservations, want-to-read list and quotas are the real ones.
- **Real:** borrowing. Borrow, and borrowing a ready reservation, create a
  real loan (creating a loan needs no keys; only opening the book does).
  There is no Return in live mode: Biblo has no early return for e-books and
  audiobooks, not even in its own app. A loan ends by itself.
- **Experimental:** protected reading for live e-book loans. It needs a
  reader-service key, included in KOReader release ZIPs with the installer
  layout described below. Choose **Download**
  in My Loans or on the title page, then **Read** to open the encrypted copy
  in KOReader's EPUB reader with your usual fonts and layout. Use the trash
  button to remove a copy.
  If Biblo asks you to open the loan in its official app first, do so and try
  again. A saved copy requires
  an online loan check after its last confirmed due date. See
  [protected reading setup](../lib/README.md#protected-reading). Demo loans
  and audiobook loans cannot be opened in the plugin.

  **Native KOReader** is the default under **Account → Settings → Loan reader**.
  If native mode cannot open the loan, the plugin uses its bundled MuPDF reader.
  You can also choose **Embedded reader** in Settings. Native mode opens from
  RAM and keeps loan annotations and reading position for that session only.
  Fixed-layout e-books such as comics use a compatibility layout on older
  KOReader engines so the artwork can be read in page order.
- **Some live writes untested.** Borrowing, want-to-read, the reminder
  settings and changing the PIN have been tried on a real account. Renewing,
  reserving a title that is out and deleting messages have only been
  exercised against the demo patrons.

The mode is the `biblo_mock` setting: `""` (the default: everything real),
`"account"` (demo patrons over the live catalogue, who can borrow)
or `"all"` (everything from the bundled snapshot, fully offline). The
`BIBLO_MOCK` environment variable overrides it.

## What it does

- **Browse** the library's front page, the page of titles that are always
  available (they never count toward your loans) and the curated categories,
  the three sections of the Home tab.
- **Search** the catalogue, with suggestions as you type (pick an author and
  you get that author's books, not every mention), recent searches and Biblo's
  filters (language, genre, audience, …). Results are e-books only by default;
  switch that off on the Search tab or in Filters.
- **Read a sample**: every title with an e-book has a free sample, an ordinary
  EPUB, which opens in KOReader's reader. The button shows download progress.
  Remove a saved sample from its title page or Settings › Downloads. A title
  you have on loan shows no sample button.
- **Read a loan** with the experimental protected EPUB renderer. It renders images
  and styles in memory and supports encrypted offline save. See
  [protected reading setup](../lib/README.md#protected-reading).
- **Titles** show the blurb, formats, year, language, publisher and series,
  whether you can borrow or reserve it, and links to more by the author, the
  rest of the series and what other readers borrowed, plus every edition with
  its details (ISBN, pages, publisher, language, contributors).
- **Borrow**, **renew**, **reserve** and keep a
  **want-to-read** list. Reservations show when they're ready to borrow and
  until when, or the expected date while in the queue.
- **Danish and English.** Settings › Language: Automatic follows KOReader's
  language, or pick Dansk or English. The Danish wording follows the official
  Biblo app (Lån, Reservér, Huskeliste, Udgaver, Sådan fungerer lån).
- **A shared device**: several people can each sign in with their own card.
  Loans and reservations show everyone's, marked with whose; borrowing asks
  whose card to use; the Account tab switches between people without a PIN.
  With one person signed in nothing of this shows.
- **Account**: your quota the way Biblo shows it (borrowed / left, and the
  30-title cap on always-available titles), with "How loans work"; loans with
  how soon they expire; reservations; want-to-read; messages from the
  library; and a notice when you have unpaid fees.
- **Settings**: your email and phone with their reminders, change PIN, add a
  person, change library (any of the 101 Danish public libraries, found by
  typing part of its name or town), the downloaded files, help.
- Pages turn with the arrows above the tabs, a swipe, or the page-turn keys;
  Back (or the arrow top left) returns to where you were, ✕ leaves Biblo.

## Install

The plugin ships a compiled Lua C module. Choose the [release ZIP](https://github.com/xdHampus/dk-library-reader/releases/latest)
for your device. Extract its `plugins/` and `settings/` folders into the
KOReader installation directory (`.adds/koreader/` on Kobo, `koreader/` on
Kindle). The bundled key lets you download protected loans after signing in.
The v0.4.0 ZIP contains just `biblo.koplugin`, which goes in `plugins/`;
follow the protected-reading setup above to configure a key for v0.4.0.

To build the plugin locally, use these commands from the repository root:

**Kobo**

```sh
nix build .#kobo
scp -r result/biblo.koplugin kobo:/mnt/onboard/.adds/koreader/plugins/
```

**Kindle** (jailbroken, with KOReader). Take the build matching the KOReader
you installed: `kindlehf` for firmware 5.16.3 and later, `kindlepw2` for older
firmware on the Paperwhite 2 and later.

```sh
nix build .#kindlehf       # or .#kindlepw2
cp -rL result/biblo.koplugin /mnt/kindle/koreader/plugins/   # Kindle mounted over USB
```

The Kindle build recipe is tblum's, from ereolenWrapper#28. Both builds pass
`lib/cross/ereader/qemu-smoke.sh` (the library loads in that KOReader's own
LuaJIT under QEMU, reaches Biblo over HTTPS and signs in a demo patron), but
neither has been tried on a device yet.

**Desktop**

```sh
nix build .#koplugin
cp -rL result/biblo.koplugin ~/.config/koreader/plugins/
```

To bundle your own provider key with a local build, use the private ZIP tool.

```sh
koreader/tools/private-bundle.sh kobo /path/to/provider-key /private/path/biblo-kobo.zip
```

Extract it into the KOReader directory that contains `plugins/` and
`settings/`. The ZIP contains the provider key and is created with mode 0600.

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

| File | What it does |
|---|---|
| `main.lua` | The KOReader plugin: menu entry, dispatcher action, opening Biblo. |
| `bibloapp.lua` | Navigation: the view stack, tabs, loading, paging. |
| `bibloactions.lua` | What the user does: borrow, reserve, renew, sign in, the dialogs. |
| `bibloviews/` | The screens, by tab: `home`, `search`, `title`, `loans`, `account`. |
| `biblokit.lua` | The UI kit: the canvas, rows, sheets and the full-screen widget. |
| `biblocovers.lua` | Cover images: the disk caches (the downloads and shelf-sized PNG thumbnails) and decoded thumbnails in memory. |
| `bibloapi.lua` | The one door to libbiblo. |
| `bibloutil.lua` | Pure helpers (dates, money, filters, paging), unit-tested. |
| `bibloi18n.lua` | The Danish, and the choice of language. |
| `biblodemo.lua` | `BIBLO_DEMO` screens for the screenshots; offline mock mode only. |

Every module name starts with `biblo`: KOReader appends plugin directories to
the end of `package.path`, so a plain `app` or `views/home` could load another
plugin's file.

## Tests

```sh
nix build .#checks.x86_64-linux.koreader-tests   # and .#checks.x86_64-linux.koreader-lint (luacheck)
```

runs, under plain LuaJIT with KOReader stubbed out (`test/stubs.lua`):

- `test/test_util.lua`: the helpers in `bibloutil.lua` and the date formats,
  in Danish and English, across daylight saving time.
- `test/test_draw.lua`: a smoke test. Every view loads from the real libbiblo
  in offline mock mode and draws through the real canvas, signed out, signed
  in and with two people on the device, without an error.
- `tools/check-i18n.lua`: every translated string has Danish, with no key
  twice; Danish nothing uses is listed. Tables that `_` reaches indirectly are
  marked `-- i18n`.

Without Nix: `luajit test/run.lua [PLUGIN_DIR]`, with `BIBLO_LIB_DIR` pointing
at a directory holding `libbiblo_lua.so` for the draw test.

## Screenshots

```sh
nix build .#koplugin
koreader/tools/screenshots.sh shots/ result front-page=frontpage search-results=search:orwell
```

Each `name=demo` pair is one emulator run with `BIBLO_DEMO=demo`, which opens a
screen at startup: `frontpage`, `always`, `categories`, `category:<n>`,
`search:<query>`, `type:<text>` (the search box with suggestions),
`pick:<text>` (and a tap on the first one), `title:<workId>`, `title2:<workId>` (its "More about this book"), `mytitle:<workId>` (signed in),
`downloading:<workId>` (the sample's download, held past 60 %),
`downloaded:<workId>`, `downloads`, `libpick:<text>` (the library search),
`loans`, `reservations`, `favorites`, `account` or `signin`; `shared:<demo>`
signs in a second sample patron first. The full list is in `biblodemo.lua`.
`WAIT` (seconds per shot, default 14) gives slow connections time for the
covers, which load one by one behind the front page's.
The demo runs only with `BIBLO_MOCK=all`, since it signs in with made-up card
numbers. The script exits 1 when a KOReader log shows the plugin failing to
load, a view failing to load or draw, or a Lua error, so a screenshot run is
also a smoke test of the real thing.

## Known gaps

- Real sign-in, real borrowing and reading, as above.
- Cover images come from the network even in fully offline mode.
- Reservations can't change pickup or expiry; there is no loan history.

## License

GPL-3.0. See [LICENSE](LICENSE).
