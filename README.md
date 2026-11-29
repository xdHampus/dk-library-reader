<h1 align="center">dk-library-reader</h1>

<p align="center">
  <strong>Borrow e-books from Danish public libraries, right on your e-reader.</strong><br>
  Browse, search, borrow and reserve from <a href="https://biblo.dk">Biblo</a> on a Kobo or a Kindle.
</p>

<p align="center">
  English · <a href="README.da.md">Dansk</a>
</p>

<table align="center">
  <tr>
    <td><img src="koreader/docs/screenshots/front-page.png" width="260" alt="Front page"></td>
    <td><img src="koreader/docs/screenshots/title.png" width="260" alt="A title"></td>
    <td><img src="koreader/docs/screenshots/loans.png" width="260" alt="Loans"></td>
  </tr>
  <tr>
    <td align="center"><sub>The library's front page</sub></td>
    <td align="center"><sub>A title, ready to borrow</sub></td>
    <td align="center"><sub>Your loans and quota</sub></td>
  </tr>
</table>

Biblo is the Danish public libraries' e-book and audiobook service, which
replaced eReolen in November 2026. This project brings it to e-readers: a
KOReader plugin for Kobo and Kindle, a native Kindle app, and the C++ library
underneath both.

## Features

- **Browse** the library's front page, the always-available titles and the
  curated categories.
- **Search** with suggestions as you type, an e-books-only switch and Biblo's
  own filters.
- **Borrow and reserve** on your real library card. Reservations show when
  they're ready.
- **Read a free sample** of any e-book, straight in KOReader.
- **Protected loans** (experimental): download an e-book loan and read it in
  KOReader or the Kindle app. KOReader release ZIPs containing `plugins/`
  and `settings/` include the reader-service key. The native Kindle preview and local
  builds use a separately configured key. See
  [protected reading setup](lib/README.md#protected-reading).
- **Your account**: loans with the quota left, renewals, want-to-read,
  messages from the library, contact details and reminders.
- **Shared e-readers**: several people can sign in on one device. Lists show
  whose loan is whose, and borrowing asks whose card to use.
- **Danish and English**, following the device's language.

Sign in with your library card and PIN, as in the Biblo app. All 101 Biblo
libraries are supported.

## Get it

| Device | Use | Status |
|---|---|---|
| **Kobo** with KOReader | [KOReader plugin](koreader/README.md) | Works |
| **Kindle** with KOReader (jailbroken) | [KOReader plugin](koreader/README.md) | Builds and passes emulated tests; not yet tried on a device |
| **Kindle**, native app (jailbroken) | [Biblo for Kindle](kindle/README.md) | Runs as a desktop preview; device build to do |
| **Desktop** KOReader | [KOReader plugin](koreader/README.md) | Works |
| **AI assistants** (Claude and other MCP clients) | [biblo-mcp](mcp/README.md) | Works |

The plugin includes a compiled library, so take the one for your device from
the [latest release](https://github.com/xdHampus/dk-library-reader/releases/latest):

| Device | Download |
|---|---|
| Kobo | `dk-library-reader-koreader-kobo-<version>.zip` |
| Kindle, firmware 5.16.3 and later | `dk-library-reader-koreader-kindlehf-<version>.zip` |
| Kindle, older firmware | `dk-library-reader-koreader-kindlepw2-<version>.zip` |

For ZIPs containing `plugins/` and `settings/`, extract both into KOReader's
installation directory (`.adds/koreader/` on Kobo, `koreader/` on Kindle).
The `settings/` folder supplies the reader-service key for protected loans.
For the v0.4.0 ZIP, copy the top-level `biblo.koplugin` into KOReader's
`plugins/` folder and follow the protected-reading setup linked above.

Or build it yourself, from the repository root:

```sh
# Kobo
nix build .#kobo
scp -r result/biblo.koplugin kobo:/mnt/onboard/.adds/koreader/plugins/

# Kindle with KOReader (mounted over USB): kindlehf for firmware 5.16.3
# and later, kindlepw2 for older firmware
nix build .#kindlehf
cp -rL result/biblo.koplugin /mnt/kindle/koreader/plugins/
```

Restart KOReader and open **Biblo** from the main menu's search tab. See the
[plugin's README](koreader/README.md) for details.

## Screenshots

<table>
  <tr>
    <td><img src="koreader/docs/screenshots/search-suggestions.png" width="260" alt="Search suggestions"></td>
    <td><img src="koreader/docs/screenshots/filters.png" width="260" alt="Search filters"></td>
    <td><img src="koreader/docs/screenshots/categories.png" width="260" alt="Categories"></td>
  </tr>
  <tr>
    <td align="center"><sub>Suggestions as you type</sub></td>
    <td align="center"><sub>Biblo's filters</sub></td>
    <td align="center"><sub>Categories</sub></td>
  </tr>
  <tr>
    <td><img src="koreader/docs/screenshots/household.png" width="260" alt="Whose card"></td>
    <td><img src="koreader/docs/screenshots/reservations.png" width="260" alt="Reservations"></td>
    <td><img src="koreader/docs/screenshots/account.png" width="260" alt="Account"></td>
  </tr>
  <tr>
    <td align="center"><sub>Borrowing on a shared device</sub></td>
    <td align="center"><sub>Reservations</sub></td>
    <td align="center"><sub>The account</sub></td>
  </tr>
</table>

The native Kindle app has the same screens, drawn in the Kindle's own style:

<table>
  <tr>
    <td><img src="kindle/docs/screenshots/home.png" width="260" alt="Kindle: home"></td>
    <td><img src="kindle/docs/screenshots/title.png" width="260" alt="Kindle: a title"></td>
    <td><img src="kindle/docs/screenshots/loans.png" width="260" alt="Kindle: loans"></td>
  </tr>
</table>

<sub>KOReader's desktop emulator at Kobo Libra size, and the Kindle app at
Paperwhite size. The catalogue is real Biblo data; the patrons are demo
accounts.</sub>

## For developers

| Folder | What it is |
|---|---|
| [`lib/`](lib/README.md) | **libbiblo**, a C++ client for Biblo's API, also usable from Lua. |
| [`koreader/`](koreader/README.md) | **biblo.koplugin**, the KOReader plugin. |
| [`kindle/`](kindle/README.md) | **Biblo for Kindle**, a native GTK 2 app for jailbroken Kindles. |
| [`mcp/`](mcp/README.md) | **biblo-mcp**, an MCP server for AI assistants. |
| [`docs/api.md`](docs/api.md) | The API reference. |

```sh
nix develop                     # compilers, libraries, GTK 2, Xvfb
nix build .#koplugin            # the plugin for desktop KOReader
kindle/tools/preview.sh         # the Kindle app at Paperwhite size
koreader/tools/screenshots.sh   # regenerate the screenshots
```

Everything runs offline with `BIBLO_MOCK=all`, against catalogue responses
recorded in `lib/mock/`.

### Releasing

The version is in `lib/VERSION` ([SemVer](https://semver.org/)); everything
else reads it. To release, set the version there, rename the changelog's
`[Unreleased]` section to it, commit, and push the tag:

```sh
git tag v0.4.0 && git push origin v0.4.0
```

The [release workflow](.github/workflows/release.yml) checks the tag against
`lib/VERSION`, builds the three plugin ZIPs, then bundles the reader-service
key and publishes the ZIPs with checksums and changelog notes. Only the
maintainer can create `v*` tags.

In GitHub **Settings → Environments**, configure the `release` environment to
allow only tags matching `v*.*.*` and require a reviewer. Store the provider
key as the environment secret `BIBLO_WDB_API_KEY`. The publish job uses it to
create `settings/biblo/wdb-api-key` inside the public ZIPs, where anyone who
downloads a ZIP can extract it.

## Thanks

The Kindle KOReader build is tblum's, from
[ereolenWrapper#28](https://github.com/xdHampus/ereolenWrapper/pull/28).
This project carries on from the earlier eReolen projects, whose history it
keeps.

## License

[MIT](LICENSE). The license covers this project's code and docs. It does not
cover the catalogue data recorded in `lib/mock/` (descriptions and cover links
belong to their publishers and DBC), the book covers in the screenshots, or
the Biblo app identifiers in `lib/src/appid.h`.

This is an independent project, not made by or affiliated with Det Digitale
Folkebibliotek or Biblo.
