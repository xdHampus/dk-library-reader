#!/bin/sh
# Smoke test: drive the app through every screen with the offline fixtures
# and check it exits cleanly, saves one PNG per step and prints nothing on
# stderr.  Usage: test/smoke.sh BINARY
set -u
BIN=$(realpath "$1")
cd "$(dirname "$0")/.." || exit 1
STEPS=home,always,categories,category=1,shelf=1,search=orwell,filters,type=orw,suggestion=1,title=result1,more,editions,related=1,searchhome,ebooks=off,ebooks=on,login,libraries,libraries=ode,libraries=xyz,signin,loans,howloans,renewall,reservations,convert=1,title=loan1,renew,return,account,messages,message=1,settings,downloads,editcontact=email,editcontact=phone,changepin,help,changelibrary,shared,account,search=orwell,title=result3,sample=60,sample=?,title=result2,borrow,sample,favorite,removesample,panel=2,downloads,title=result2,removesample,panel=1,downloads,lang=da,home,loans
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/data"
BIBLO_MOCK=all BIBLO_AGENCY=746100 BIBLO_DATA="$TMP/data" BIBLO_MOCK_DIR="$PWD/../lib/mock" LC_ALL=C.UTF-8 \
    xvfb-run -a -s "-screen 0 1236x1648x24 -dpi 300" "$BIN" --shot "$TMP/png" --steps "$STEPS" \
    >"$TMP/out" 2>"$TMP/err"
rc=$?
want=$(echo "$STEPS" | tr ',' '\n' | wc -l)
got=$(ls "$TMP/png" 2>/dev/null | grep -c '\.png$')
fail=0
[ "$rc" -eq 0 ] || { echo "smoke: exit status $rc"; fail=1; }
[ "$got" -eq "$want" ] || { echo "smoke: $got of $want screenshots"; fail=1; }
if [ -s "$TMP/err" ]; then echo "smoke: stderr:"; cat "$TMP/err"; fail=1; fi
[ "$fail" -eq 0 ] && echo "smoke: $want steps OK"
exit "$fail"
