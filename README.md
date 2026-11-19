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
  reservation are the real thing, tested on a real account. Biblo has no early return at all: e-book loans end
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
- **Protected reading is experimental and disabled by default.** The Kindle
  desktop preview renders loans in a paginated EPUB view. The KOReader plugin
  displays extracted text. Decrypted resources and keys stay in memory. An
  online session ends after 15 minutes or at loan expiry, whichever is earlier.
  The Kindle app remains a desktop preview.
- Enable live use only after approval for this integration. An approved
  setup uses `BIBLO_WDB_APPROVED=1` and the provider's client key
  (`BIBLO_WDB_API_KEY` or `wdb-api-key` in the private state directory).
  The loan must already have a provider checkout. The Kindle desktop preview
  has opened a live loan and reopened its encrypted offline copy. Physical
  device validation is still pending.
- The download cache uses authenticated encryption for the entire archive.
  It keeps one book until its checkout or loan ends, for at most 24 hours.
  Expired files are removed the next time the app checks the cache, and
  signing out clears it. Set `BIBLO_LOAN_CACHE_DIR` to an empty value to
  disable caching or to a directory excluded from device backups.
- **Offline reading needs separate provider approval.** With
  `BIBLO_WDB_OFFLINE_APPROVED=1`, choose **Save offline** in the reader.
  Each account keeps one encrypted offline book and gets a random software key
  on its first save. No passphrase is required.
  **Offline book** reopens it without network access until the last confirmed
  loan or checkout expiry. Once locked, **Check with Biblo** reopens a
  confirmed renewal or removes a confirmed inactive loan. Failed checks leave
  the download in place. Signing out deletes that account's book and key.
- Keys default to `loan-keys` under app state. Set `BIBLO_LOAN_KEY_DIR`
  to a writable internal directory outside the USB-visible volume and backups
  where one has been verified. The software key can be copied with sufficient
  filesystem access; this does not provide hardware-backed protection. The
  recorded clock floor cannot stop rollback of a full backup or modified
  device. Keep offline use disabled until the provider accepts this design.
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

