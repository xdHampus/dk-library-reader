#!/usr/bin/env bash
# Build a KOReader installation ZIP with a provider key for private use.
set -euo pipefail

if [[ $# != 3 ]]; then
    echo "Usage: $0 {kobo|kindlehf|kindlepw2|koplugin} KEY_FILE OUTPUT.zip" >&2
    exit 2
fi

target=$1
case "$target" in
    kobo|kindlehf|kindlepw2|koplugin) ;;
    *) echo "Unknown KOReader target" >&2; exit 2 ;;
esac
key_file=$(realpath -- "$2")
archive="$(realpath -m -- "$(dirname -- "$3")")/$(basename -- "$3")"
[[ -f "$key_file" && -s "$key_file" ]] || { echo "A provider key file is required" >&2; exit 2; }
[[ ! -e "$archive" && ! -L "$archive" ]] || { echo "Output already exists" >&2; exit 2; }

repo=$(cd -- "$(dirname -- "$0")/../.." && pwd)
case "$archive" in
    "$repo/"*|/nix/store/*) echo "Choose a private output path outside the repository and Nix store" >&2; exit 2 ;;
esac
package=$(cd "$repo" && nix build --no-link --print-out-paths ".#$target")

# Add the key after the reproducible Nix build. The key and the resulting
# ZIP must stay outside Git and the Nix store.
umask 077
python3 - "$package/biblo.koplugin" "$key_file" "$archive" <<'PY'
import os
import sys
import tempfile
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

plugin, key_file, archive = map(Path, sys.argv[1:])
key = key_file.read_bytes()
if not key.strip():
    raise SystemExit("The provider key file is empty")
if not (plugin / "lib/libbiblo_lua.so").is_file():
    raise SystemExit("The built plugin is missing its Lua library")

fd, temporary = tempfile.mkstemp(dir=archive.parent)
os.close(fd)
try:
    with ZipFile(temporary, "w", compression=ZIP_DEFLATED, strict_timestamps=False) as bundle:
        for file in sorted(plugin.rglob("*")):
            if file.is_file():
                name = Path("plugins/biblo.koplugin") / file.relative_to(plugin)
                bundle.write(file, name.as_posix())
        entry = ZipInfo("settings/biblo/wdb-api-key")
        entry.create_system = 3
        entry.external_attr = 0o100600 << 16
        bundle.writestr(entry, key)
    os.link(temporary, archive)
finally:
    os.unlink(temporary)
PY
