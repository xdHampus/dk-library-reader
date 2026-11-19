#!/bin/sh
# Retake the README screenshots into DIR (default: docs/screenshots), each in
# its own fresh, fully offline session. Compare before committing:
#   tools/screenshots.sh /tmp/shots
#   compare -metric AE docs/screenshots/home.png /tmp/shots/home.png null:
cd "$(dirname "$0")/.." || exit 1
OUT=${1:-docs/screenshots}
PATH="/nix/var/nix/profiles/default/bin:$PATH"
case $OUT in /*) ;; *) OUT=$PWD/$OUT ;; esac
mkdir -p "$OUT/da"
nix develop .. --command sh -s "$OUT" <<'SH'
set -e
OUT=$1
make -s
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
export BIBLO_MOCK=all BIBLO_AGENCY=746100
# shot NAME LANG STEPS: the last step's picture becomes NAME.png. English
# follows the (non-Danish) locale, so Settings shows "Automatic (English)".
shot() {
    d="$TMP/$1"; mkdir -p "$d/data"
    if [ "$2" = da ]; then export BIBLO_LANG=da; else unset BIBLO_LANG; fi
    BIBLO_DATA="$d/data" LC_ALL=C.UTF-8 xvfb-run -a -s "-screen 0 1236x1648x24 -dpi 300" \
        ./build/biblo --shot "$d/png" --steps "$3" >/dev/null
    # Half size in greyscale, as committed.
    magick "$(ls -v "$d/png"/*.png | tail -1)" -resize 50% -colorspace Gray "$OUT/$1.png"
}
shot home en home
shot categories en categories
shot search en search=orwell
shot search-suggestions en search=orwell,type=orw
shot filters en search=orwell,filters
shot shelf en shelf=1
shot title en signin,search=orwell,title=result2
shot title-details en signin,search=orwell,title=result2,more
shot sample-downloading en signin,search=orwell,title=result2,sample=60
shot title-sample en signin,search=orwell,title=result2,sample
shot downloads en signin,search=orwell,title=result2,sample,search=orwell,title=result1,sample,downloads
shot editions en signin,search=orwell,title=result2,editions
shot loans en shared,loans
shot how-loans-work en signin,loans,howloans
shot reservations en shared,reservations
shot title-on-loan en shared,loans,title=loan1
shot whose-card en shared,search=orwell,title=result2,borrow
shot account en shared,account
shot messages en signin,messages
shot settings en signin,settings
shot sign-in en login
shot library-search en login,libraries=ode
shot da/home da home
shot da/loans da shared,loans
shot da/title da signin,search=orwell,title=result2
shot da/account da shared,account
SH
