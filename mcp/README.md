# biblo-mcp

Biblo, the Danish public libraries' e-book and audiobook service, as an
[MCP](https://modelcontextprotocol.io) server: one program with
[libbiblo](../lib) compiled in, speaking MCP over stdio.

An assistant can search and browse the catalogue, read a title's details,
see everyone's loans, reservations and want-to-read lists, borrow, reserve,
renew, and fetch free samples (EPUB for e-books, MP3 for audiobooks).
Reading or listening to a loan still happens in the Biblo app.

## Install

With Nix:

```sh
nix profile install github:xdHampus/dk-library-reader#mcp   # or: nix build .#mcp
```

From source (needs CMake, libcurl, cpr and nlohmann_json):

```sh
cmake -S mcp -B build/mcp && cmake --build build/mcp
sudo cmake --install build/mcp
```

## Sign in

Once, in a terminal. The PIN is read without echo and never stored, and it
never passes through the model:

```sh
biblo-mcp login              # asks for your library, card number or CPR, and PIN
biblo-mcp login              # again for each person in the household
biblo-mcp status
```

Tokens are kept in `~/.local/share/biblo-mcp` (macOS: `~/Library/Application
Support/biblo-mcp`, or `BIBLO_STATE`). `biblo-mcp logout [--all]` signs out.

## Add it to a client

Claude Code:

```sh
claude mcp add biblo -- biblo-mcp
```

Claude Desktop and other clients (`mcpServers` in their config):

```json
{ "mcpServers": { "biblo": { "command": "biblo-mcp" } } }
```

Try it without a card on recorded demo data: `BIBLO_MOCK=all BIBLO_LIBRARY=746100`
in the server's environment (and `biblo-mcp login` accepts any card and PIN).

## Tools

| Tool | |
|---|---|
| `biblo_search`, `biblo_suggest`, `biblo_filters` | Search (e-books only by default), autocomplete, filters |
| `biblo_title`, `biblo_related` | A title's details; more by the author, series, readers also borrowed |
| `biblo_browse`, `biblo_categories`, `biblo_category` | Front page, always-available titles, categories |
| `biblo_libraries` | Library ids |
| `biblo_sample` | Download a free sample (EPUB or MP3) |
| `biblo_people`, `biblo_switch_person` | Who is signed in |
| `biblo_account`, `biblo_loans`, `biblo_reservations`, `biblo_want_to_read`, `biblo_messages` | A card's state; loans and reservations default to everyone's |
| `biblo_borrow`, `biblo_reserve`, `biblo_borrow_reserved`, `biblo_cancel_reservation`, `biblo_renew`, `biblo_set_want_to_read` | Actions on a card (`account` picks whose; `format: "audiobook"` for the audiobook) |

Borrowing is marked destructive (a loan can't be returned early) and the
server's instructions ask the assistant to confirm before it borrows,
reserves or cancels.

## Bundle (.mcpb)

`mcpb/manifest.json` is a draft manifest for a one-click
[MCP Bundle](https://github.com/anthropics/mcpb) (Claude Desktop). Packing it
needs a portable `biblo-mcp` per platform (a static build, not the Nix one)
in `mcpb/server/`; that build does not exist yet.
