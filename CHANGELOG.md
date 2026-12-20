# Changelog

All notable changes to dk-library-reader. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/). The version lives in `lib/VERSION`;
a release is the tag `v<version>` (see "Releasing" in the README).

## [Unreleased]

### Changed

- When Biblo's reader service refuses an e-book download, the error now
  includes the HTTP status and the service's own explanation, for example
  `(HTTP 403, PERMISSION_DENIED, This endpoint is only for the official apps
  and SDK. ...)`, instead of only "didn't provide an e-book download".

## [0.4.0] - 2026-11-29

The first release of the Biblo version, after eReolen stopped lending on
17 November 2026.

### Added

- **KOReader plugin** for Kobo and jailbroken Kindles (`kindlehf` for
  firmware 5.16.3 and later, `kindlepw2` for older firmware): browse Biblo's
  front page, categories and search, borrow, reserve and renew, keep a
  want-to-read list, and read free samples. Several people can share one
  device. Danish and English.
- Protected e-book loans: download a loan, read it in KOReader, and delete the
  download again. Experimental. Reading works out of the box: Biblo's
  reader-service key — the standard app-level key the official app ships — is
  bundled, and `BIBLO_WDB_API_KEY` or a `wdb-api-key` file can override it.
- eReolen Global titles, which are lent through OverDrive's Libby, link to
  Libby with a QR code for the phone instead of offering Borrow.
- Comics and other fixed-layout books open readably.
- **libbiblo**, the C++ library underneath, with a Lua module for KOReader
  and a command-line tool.
- **Native Kindle app** (GTK 2), runs on the desktop so far.
- **MCP server**, for using Biblo from an AI assistant.

### Performance

- Pages load in the background, so KOReader stays responsive; downloads have
  their own lane and don't hold up other pages.
- Connections are reused, shelves load in parallel, and the front page and
  categories are cached on the device.
- Covers download in the background and are kept as small thumbnails.
