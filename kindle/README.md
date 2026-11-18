# Biblo for Kindle

A native app for jailbroken Kindles that browses and borrows from
[Biblo](https://biblo.dk), the Danish public libraries' e-book service. It is a
GTK 2 program, like the Kindle's own apps, drawn to look at home next to them:
white pages, black type, paged lists and a bottom tab bar.

|  |  |  |
|---|---|---|
| ![Home](docs/screenshots/home.png) | ![Search](docs/screenshots/search.png) | ![Title](docs/screenshots/title.png) |
| The library's own front page, as shelves of covers. | Search the catalogue. | A title: availability, borrow, want to read, more by the author. |
| ![Loans](docs/screenshots/loans.png) | ![On loan](docs/screenshots/title-on-loan.png) | ![Account](docs/screenshots/account.png) |
| Everyone's loans on a shared Kindle, with whose each is. | A loan can be returned early. | The people on the Kindle, the active card and its quota. |
| ![Whose card](docs/screenshots/whose-card.png) | | |
| Borrowing on a shared Kindle: whose card? | | |
| ![Sign in](docs/screenshots/sign-in.png) | ![Shelf](docs/screenshots/shelf.png) | ![Reservations](docs/screenshots/reservations.png) |
| Sign in with any of the 101 Biblo libraries. | "See all" on a front-page shelf. | Reservations, with the expected date. |

<sub>Desktop preview at Kindle Paperwhite 5 resolution (1236×1648), in
greyscale like the device. The catalogue is live Biblo data recorded for
offline use; the patrons are demo accounts, two of them sharing the Kindle.</sub>

## Status

- **Browsing is real.** Front page, search, titles and related lists come from
  Biblo's API (`api.detdigitalefolkebibliotek.dk`) through `libbiblo`, signed
  out, exactly as the Biblo app sees them.
- **Signing in is real.** The card number and PIN go to login.bib.dk's
  library form, as in the Biblo app; the PIN is not stored, only the
  session. Loans, reservations, want-to-read and quotas are your real ones.
- **Borrowing and returning are not built yet.** Biblo gives a book's key only
  to its own app, so Borrow and Return are greyed out with a note to use the
  Biblo app; loans made there show up here. `BIBLO_MOCK=account` swaps in demo
  patrons that can borrow and return.
- **Several people can share the Kindle.** Each signs in with their own card.
  Loans and reservations show everyone's, marked with whose; Borrow and
  Reserve ask whose card to use, with each card's free loans; the Account
  page switches people without a PIN. With one person signed in it looks
  exactly as before.
- **Reading is not there yet.** A loan shows "Reading on the Kindle isn't
  available yet" instead of a download.
- **Runs on the desktop only so far.** The device build (KUAL launcher and an
  ARM cross build) is still to do.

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
| `BIBLO_DATA` | `~/.local/share/biblo-kindle` | Session, demo-patron state and cover cache. |
| `BIBLO_MOCK_DIR` | found next to the binary | The recorded data in `lib/mock`. |

Screenshot steps: `home`, `search=<q>`, `shelf=<n>`, `title=<workId|resultN|loanN|shelfN:M>`,
`loans`, `reservations`, `account`, `login`, `libraries`, `signin`, `shared`
(two demo people, the first active), `borrow`,
`reserve`, `return`, `favorite`, `related=<n>`, `page=<n>`.
