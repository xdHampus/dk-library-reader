#!/usr/bin/env bash
# Take the README screenshots from the KOReader desktop emulator, offline.
#
#   koreader/tools/screenshots.sh OUT_DIR PLUGIN_PARENT name=demo [name=demo ...]
#
# PLUGIN_PARENT is a directory holding biblo.koplugin (e.g. result/ from
# `nix build .#koplugin`). Each name=demo pair is one KOReader run with
# BIBLO_DEMO=demo (see biblodemo.lua) and BIBLO_MOCK=all, saved as
# OUT_DIR/name.png in grayscale, with KOReader's log as OUT_DIR/name.log.
# BIBLO_LANG=da takes the shots in Danish. Kobo Libra 2 geometry, 1264x1680
# at 300 dpi.
#
# Also a smoke test of the real thing: exits 1 when a log shows the plugin
# failing to load, a view failing to load or draw, or a Lua error.
#
# Runs nixpkgs' KOReader (same nixpkgs as the plugin, so one glibc) under Xvfb.
# Needs network only for cover images; the catalogue comes from lib/mock.
set -euo pipefail

out=$(realpath -m "$1"); plugins=$(realpath "$2"); shift 2
root=$(cd "$(dirname "$0")/../.." && pwd)
export PATH="/nix/var/nix/profiles/default/bin:$PATH"
KO=$(cd "$root" && nix build --no-link --print-out-paths --impure --expr \
    '(builtins.getFlake (toString ./.)).inputs.nixpkgs.legacyPackages.x86_64-linux.koreader')
WAIT=${WAIT:-14}
mkdir -p "$out"
failed=0

for pair in "$@"; do
    name=${pair%%=*}; demo=${pair#*=}
    home=$(mktemp -d)
    mkdir -p "$home/.config/koreader" "$home/books"
    # Skip the quickstart guide (and its colour-rendering popup) and start in
    # the file manager, with the plugin found through extra_plugin_paths.
    cat > "$home/.config/koreader/settings.reader.lua" <<LUA
return {
    ["extra_plugin_paths"] = { "$plugins" },
    ["quickstart_shown_version"] = 999999999,
    ["color_rendering"] = false,
    ["start_with"] = "filemanager",
    ["home_dir"] = "$home/books",
    ["lastdir"] = "$home/books",
}
LUA
    ( cd "$root" && nix develop --command env HOME="$home" XDG_CONFIG_HOME="$home/.config" \
        EMULATE_READER_W=1264 EMULATE_READER_H=1680 EMULATE_READER_DPI=300 \
        BIBLO_MOCK=all BIBLO_DEMO="$demo" BIBLO_LANG="${BIBLO_LANG:-en}" \
        xvfb-run -a -s '-screen 0 1264x1680x24' sh -c '
            "$0/bin/koreader" "$1/books" > "$1/ko.log" 2>&1 &
            pid=$!
            sleep "$2"
            import -window root "$3.raw.png"
            magick "$3.raw.png" -colorspace Gray "$3"; rm -f "$3.raw.png"
            kill $pid 2>/dev/null; sleep 1; kill -9 $pid 2>/dev/null; exit 0
        ' "$KO" "$home" "$WAIT" "$out/$name.png" ) 2>&1 | grep -v 'evaluation warning\|uncommitted' || true
    cp "$home/ko.log" "$out/$name.log" 2>/dev/null || true
    if grep -E 'Biblo: (drawing|loading .*) failed|Error when loading .*biblo|stack traceback' "$home/ko.log"; then
        echo "FAILED $name: see $out/$name.log"
        failed=1
    fi
    rm -rf "$home"
    echo "saved $out/$name.png"
done
exit $failed
