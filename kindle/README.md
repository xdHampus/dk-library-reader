# Biblo for Kindle

A native app for jailbroken Kindles that browses and borrows from
[Biblo](https://biblo.dk), the Danish public libraries' e-book service. It is a
GTK 2 program, like the Kindle's own apps, drawn to look at home next to them:
white pages, black type, paged lists and a bottom tab bar.

|  |  |  |
|---|---|---|
| ![Home](docs/screenshots/home.png) | ![Search](docs/screenshots/search.png) | ![Filters](docs/screenshots/filters.png) |
| Home: Discover (the library's front page), Always available and Categories. | Search, e-books only by default. | Narrow a search: the library's filters as chips, with Clear and Show results. |
| ![Title](docs/screenshots/title.png) | ![Details](docs/screenshots/title-details.png) | ![Editions](docs/screenshots/editions.png) |
| A title, like the Biblo app's: cover, formats, where you stand, the actions, the facts. The heart is Want to read. | More about this book: the whole blurb, details, editions, related lists. | Every edition, with ISBN, pages and contributors. |
| ![Loans](docs/screenshots/loans.png) | ![How loans work](docs/screenshots/how-loans-work.png) | ![Reservations](docs/screenshots/reservations.png) |
| Loans with what's left of the quota, renew, unpaid fees. | How loans work, from Biblo's own explanation. | Ready to borrow, and the queue. |
| ![On loan](docs/screenshots/title-on-loan.png) | ![Whose card](docs/screenshots/whose-card.png) | ![Account](docs/screenshots/account.png) |
| A loan: when it expires, and renew. No sample button for your own loan. | Borrowing on a shared Kindle: whose card? A sheet from the bottom. | The people on the Kindle, the card, the quotas. |
| ![Messages](docs/screenshots/messages.png) | ![Settings](docs/screenshots/settings.png) | ![Sign in](docs/screenshots/sign-in.png) |
| Messages from the library. | Contact details, reminders, PIN, library, downloads, help. | Sign in with any of the 101 Biblo libraries. |
| ![Suggestions](docs/screenshots/search-suggestions.png) | ![Categories](docs/screenshots/categories.png) | ![Library search](docs/screenshots/library-search.png) |
| Suggestions as you type: authors, subjects, titles. | The curated categories as tiles; each opens its shelves. | Choosing the library: type part of its name or town ("ode"); æ/ø/å or ae/oe/aa both work. |
| ![Sample downloading](docs/screenshots/sample-downloading.png) | ![Sample downloaded](docs/screenshots/title-sample.png) | ![Downloads](docs/screenshots/downloads.png) |
| A sample downloading: the button fills as it goes; tap it to stop. | Downloaded, with the trash to remove it again. | Settings → Downloads: what is saved on the Kindle, each with Remove. |

<sub>Desktop preview at Kindle Paperwhite 5 resolution (1236×1648), in
greyscale like the device. The catalogue is live Biblo data recorded for
offline use; the patrons are demo accounts, two of them sharing the Kindle.</sub>

## Languages

Danish and English. Settings → Language cycles Automatic / Dansk / English;
Automatic follows the Kindle's own language (its `LANG` / `LC_ALL` /
`LC_MESSAGES`). `BIBLO_LANG=da|en` overrides both. The Danish wording follows
Biblo's own app (Lån, Reservér, Huskeliste, Udgaver, Emnetal, "Sådan fungerer
lån"), dates read "24. nov. 2026", and the library's error codes are shown as
Danish sentences.

| | |
|---|---|
| ![Forside](docs/screenshots/da/home.png) | ![Lån](docs/screenshots/da/loans.png) |
| Forsiden på dansk. | Lån, med lånekvoten og en udestående betaling. |

Also in `docs/screenshots/da/`: the title page and the account.

## Status

- **Browsing is real.** Front page, search, titles and related lists come from
  Biblo's API (`api.detdigitalefolkebibliotek.dk`) through `libbiblo`, signed
  out, exactly as the Biblo app sees them.
- **Signing in is real.** The card number and PIN go to login.bib.dk's
  library form, as in the Biblo app; the PIN is not stored, only the
  session. Loans, reservations, want-to-read and quotas are your real ones.
- **Borrowing is real.** Borrow (and borrowing a ready reservation) creates a
  real loan on your card. There is no
  Return: Biblo has no early return for e-books or audiobooks (not even in its
  own app), so a loan simply ends on its due date.
- **Several people can share the Kindle.** Each signs in with their own card.
  Loans and reservations show everyone's, marked with whose; Borrow and
  Reserve ask whose card to use, with each card's free loans; the Account
  page switches people without a PIN. With one person signed in it looks
  exactly as before.
- **Everything else Biblo's app has for e-books**: free samples (a plain EPUB,
  converted for the Kindle when `BIBLO_CONVERT` is set, and put in the
  documents folder; progress on the button, removed again with the trash or
  under Settings → Downloads), search filters and recent searches, reservations split
  into ready and queued, renewing loans, the loan quota with "How loans work",
  unpaid-fee notices, messages from the library, editions and catalogue
  details, and settings: email and phone with reminders, change PIN, change
  library, help.
- **Protected reading is experimental.** The downloadable Kindle KOReader ZIP
  configures the KOReader plugin. The native Kindle preview uses its own
  reader-service key setting. Use **Download** on a live e-book
  loan, then **Read** to open the encrypted offline copy. The trash button
  removes that loan's saved copy. The paginated EPUB view has a table of
  contents and a **Reading settings** menu for font, text size, margins, line
  spacing and text alignment. The app uses the saved settings for every loan.
  The reader runs EPUB.js in an ephemeral WebKitGTK process and receives book
  resources over a private socket.
  See [protected reading setup](../lib/README.md#protected-reading).
- **Runs on the desktop only so far.** The device build is still to do: an
  ARM cross build with KOReader's `kindlehf` toolchain (firmware 5.16.3 and
  later) against the firmware's own GTK 2, and a KPM package that registers the
  app with the Kindle's app manager. Like anything native on a Kindle, it will
  need a jailbroken device; it does not need KOReader.

## Preview on a desktop

```sh
kindle/tools/preview.sh --shot shots/demo --steps home,search=orwell,title=result2
```

That builds `libbiblo` and the app inside the repo's `nix develop` shell and
runs it under Xvfb at Paperwhite size, saving a PNG after each step. Without
`--shot` it just runs (open it with `xvfb-run`'s display, or run
`build/biblo` directly in a desktop session).

Environment:

| Variable | Default | |
|---|---|---|
| `BIBLO_MOCK` | live (`all` in preview.sh) | `all`: fully offline. `account`: live catalogue, demo patrons. Empty or `live`: everything real. |
| `BIBLO_AGENCY` | (none) | Library id, e.g. `746100` for Odense. Otherwise chosen on the sign-in screen. |
| `BIBLO_DATA` | `~/.local/share/biblo-kindle` | Session, demo-patron state, cover cache and reading settings. |
| `BIBLO_MOCK_DIR` | found next to the binary | The recorded data in `lib/mock`. |
| `BIBLO_LANG` | (Settings, then the Kindle's locale) | `da` or `en`. |
| `BIBLO_CONVERT` | (none) | EPUB → AZW3 converter for samples, called as `<conv> --no-push --out-dir DIR file.epub`. Without it samples stay EPUB. |
| `BIBLO_DOCUMENTS` | `<BIBLO_DATA>/documents` | Where samples go; on a Kindle, `/mnt/us/documents`. |

`--steps` runs only with `BIBLO_MOCK=all`: the steps sign in with demo cards
and borrow, so they never touch a real library.

Screenshot steps: `home`, `always`, `categories`, `category=<n>`, `search=<q>`, `type=<text>` (typed, with
suggestions), `suggestion=<n>` (pick one), `searchhome` (empty search with recent
searches), `ebooks=on|off`, `filters`, `shelf=<n>`,
`title=<workId|resultN|loanN|shelfN:M>`, `page=<n>`, `more` (More about this book), `editions`,
`sample` (download it), `sample=<percent>` (shown stopped there; `?` for an unknown size),
`removesample` (the trash), `panel=<n>` (tap the n-th button of an open panel), `downloads`,
`loans`, `reservations`, `howloans`, `renew`, `renewall`, `convert=<n>` (borrow
the n-th ready reservation), `account`, `messages`, `message=<n>`, `settings`,
`editcontact=email|phone`, `changepin`, `help`, `changelibrary`, `login`,
`libraries[=<text>]` (with that typed in its search field), `signin`, `shared` (two demo people, the first active), `borrow`,
`reserve`, `favorite`, `libby` (the "Open in Libby" sheet of an eReolen Global title), `related=<n>`,
`lang=da|en|auto`, `wait`.

`tools/screenshots.sh DIR` retakes every picture in this README into `DIR`
(each in a fresh offline session, halved and in greyscale as committed);
compare with `compare -metric AE`. Only lines that count days from today
("Expires in 5 days", "Today") change with the date.

## Tests

```sh
nix develop --command make -C kindle check     # or: nix build .#checks.x86_64-linux.kindle-tests
```

- `make test`: unit tests (doctest) for the data layer against libbiblo's
  offline fixtures: dates and days left, the JSON-to-struct mapping, the
  shelves rule, the text helpers and translations, the library filter, the
  download helpers (progress, sizes, the throttle) and a sample's download,
  cancel and removal against the offline data, the worker pool and the
  stale-result guard; and the translation check, which fails when a string
  passed to `tr()`/`trf()`/`N_()` has no Danish and lists unused entries.
- `make smoke`: `test/smoke.sh` drives the app through every screen offline
  under Xvfb and checks the exit status, one PNG per step and a silent stderr.

## Source

| File | |
|---|---|
| `src/main.cpp` | Navigation (`go`, `open`, `goBack`), the session cache, GTK plumbing, `main`. |
| `src/app.h` | `App` (state shared across screens), `Screen`, navigation. |
| `src/async.{h,cpp}` | The worker pools, `async()`, and `Slot` (generation counters that drop stale answers). Its header states the threading rules. |
| `src/core.{h,cpp}` | libbiblo to structs; the cover download. No GTK. |
| `src/downloads.{h,cpp}` | Downloaded files and the per-download state (any `kind`; samples today): progress, saving a sample, removing a file and its copies. No GTK. |
| `src/draw.{h,cpp}`, `src/icons.cpp` | Text, rules, buttons, chips, header, tab bar, pager, sheets, icons; layout constants; `paginate`. |
| `src/rows.{h,cpp}` | Book rows and settings-style rows. |
| `src/covers.{h,cpp}` | The cover cache (greyscale, scaled once per size, capped). |
| `src/screen_*.cpp` | One file per area: home, search (with filters), loans, title (with More about this book, editions, the whose-card sheet), downloads (samples with progress, remove, Settings → Downloads), account (with messages and settings), login (with the library search). |
| `src/preview.cpp` | The `--shot`/`--steps` screenshot driver. |
| `src/i18n.{h,cpp}`, `src/text.{h,cpp}` | Danish and English; small text helpers. |

The main thread never calls `Core`: a call holds Core's mutex for the whole
network round trip. Screens start loads with `async()` and draw from `App`.
