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
| Loans with due dates; reservations on the next tab. | A title you have on loan can be returned early. | Card, library and how much of your quota is used. |
| ![Sign in](docs/screenshots/sign-in.png) | ![Shelf](docs/screenshots/shelf.png) | ![Reservations](docs/screenshots/reservations.png) |
| Sign in with any of the 101 Biblo libraries. | "See all" on a front-page shelf. | Reservations, with the expected date. |

<sub>Desktop preview at Kindle Paperwhite 5 resolution (1236×1648), in
greyscale like the device. The catalogue is live Biblo data recorded for
offline use; the patron is a demo account.</sub>

## Status

- **Browsing is real.** Front page, search, titles and related lists come from
  Biblo's API (`api.detdigitalefolkebibliotek.dk`) through `libbiblo`, signed
  out, exactly as the Biblo app sees them.
- **Signing in and borrowing are simulated.** Biblo signs in through
  login.bib.dk in a browser, and a real loan hands the book's key to the
  official app only. Until that is worked out, the app runs a demo patron:
  borrow, return, reserve and want-to-read all work and persist, but nothing
  reaches the library. The screens say so.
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
| `BIBLO_MOCK` | `account` (`all` in preview.sh) | `all`: fully offline. `account`: live catalogue, demo patron. Empty: live, which fails at sign-in for now. |
| `BIBLO_AGENCY` | (none) | Library id, e.g. `746100` for Odense. Otherwise chosen on the sign-in screen. |
| `BIBLO_DATA` | `~/.local/share/biblo-kindle` | Session, demo-patron state and cover cache. |
| `BIBLO_MOCK_DIR` | found next to the binary | The recorded data in `lib/mock`. |

Screenshot steps: `home`, `search=<q>`, `shelf=<n>`, `title=<workId|resultN|loanN|shelfN:M>`,
`loans`, `reservations`, `account`, `login`, `libraries`, `signin`, `borrow`,
`reserve`, `return`, `favorite`, `related=<n>`, `page=<n>`.
