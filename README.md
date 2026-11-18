# biblo-ereader

Borrow from [Biblo](https://biblo.dk), the Danish public libraries' e-book
service, on e-readers. Biblo replaced eReolen in November 2026; this repo
replaces the three eReolen projects that came before it (the wrapper, the
KOReader plugin and the Kindle port), with their history kept.

| Part | What it is |
|---|---|
| [`lib/`](lib/README.md) | **libbiblo**, a C++ client for Biblo's API. `libbiblo.so` for C++, `libbiblo_lua.so` for Lua. |
| [`koreader/`](koreader/README.md) | **biblo.koplugin**, a KOReader plugin. Desktop and Kobo builds. |
| [`kindle/`](kindle/README.md) | **Biblo for Kindle**, a native GTK 2 app for jailbroken Kindles (desktop preview so far). |
| [`docs/api.md`](docs/api.md) | The reverse-engineered API reference. |

KOReader (Kobo Libra) on the left, Kindle (Paperwhite 5) on the right:

![Front page](docs/compare/front-page.png)
![Search](docs/compare/search-results.png)
![Title on loan](docs/compare/title.png)
![Loans](docs/compare/loans.png)
![Account](docs/compare/account.png)
![Borrowing on a shared device](docs/compare/household.png)

## Status

- **Browsing is real**: libraries, the front page, categories, search, titles
  and "more by the author" lists come live from Biblo, signed out.
- **Sign-in and borrowing are simulated** with a demo patron. Biblo signs in
  through a login.bib.dk web page, and a real loan hands the book's key only
  to the official app. Borrow, return, reserve and want-to-read all work
  against the demo patron and persist, but nothing reaches the library. Both
  front ends say so on screen.
- **Shared devices**: several people can sign in on one e-reader. Lists show
  everyone's loans with whose they are, borrowing asks whose card, and
  switching person needs no PIN. One person signed in looks as before.
- **Reading a loan is not implemented.**
- **Devices**: the Kobo plugin builds (`nix build .#kobo`). The Kindle app runs
  as a desktop preview; its device build is still to do.

## Build

```sh
nix develop                       # compilers, libcpr, LuaJIT headers, GTK 2, Xvfb
nix build .#koplugin              # the plugin for desktop KOReader
nix build .#kobo                  # the plugin for a Kobo
kindle/tools/preview.sh           # the Kindle app at Paperwhite size under Xvfb
koreader/tools/screenshots.sh     # regenerate the KOReader screenshots
```

Everything runs offline with `BIBLO_MOCK=all`, against catalogue responses
recorded in `lib/mock/`.

