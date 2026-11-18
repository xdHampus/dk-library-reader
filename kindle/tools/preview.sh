#!/bin/sh
# Run the Kindle app at Paperwhite 5 size under Xvfb.
#   tools/preview.sh --shot DIR --steps home,search=orwell,title=result1
# Defaults: offline demo data (BIBLO_MOCK=all) for Odense (746100), with a
# throwaway state directory unless BIBLO_DATA is set.
cd "$(dirname "$0")/.." || exit 1
: "${HOME:=$(getent passwd "$(id -u)" | cut -d: -f6)}"; export HOME
PATH="/nix/var/nix/profiles/default/bin:$PATH"
: "${BIBLO_MOCK:=all}"; export BIBLO_MOCK
: "${BIBLO_AGENCY:=746100}"; export BIBLO_AGENCY
if [ -z "$BIBLO_DATA" ]; then BIBLO_DATA=$(mktemp -d); export BIBLO_DATA; trap 'rm -rf "$BIBLO_DATA"' EXIT; fi
nix develop .. --command sh -c 'make -s && xvfb-run -a -s "-screen 0 1236x1648x24 -dpi 300" ./build/biblo "$@"' preview "$@"
