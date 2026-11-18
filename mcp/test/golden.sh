#!/usr/bin/env bash
# ctest mcp-golden: pipe requests.jsonl through biblo-mcp on the offline demo
# data and check every response against expected.txt. A demo patron is
# signed in first with the terminal command, as a user would.
#   golden.sh <biblo-mcp> <mock dir>
set -euo pipefail
bin=$1 mock=$2 here=$(cd "$(dirname "$0")" && pwd)
state=$(mktemp -d)
trap 'rm -rf "$state"' EXIT
export BIBLO_MOCK=all BIBLO_MOCK_DIR=$mock BIBLO_STATE=$state BIBLO_LIBRARY=746100

# The server starts with nobody signed in; requests up to 16 run like that.
# Then a terminal sign-in happens while it runs, and 17/18 must see it.
out=$state/out.jsonl
{
    head -n 16 "$here/requests.jsonl"
    # Wait until the server has answered everything so far, then sign in.
    for _ in $(seq 100); do [ "$(wc -l < "$out" 2>/dev/null || echo 0)" -ge 15 ] && break; sleep 0.1; done
    printf '1234567890\n0000\n' | "$bin" login --library 746100 > /dev/null 2>&1
    tail -n +17 "$here/requests.jsonl"
} | "$bin" > "$out"

fail=0
n=0
mapfile -t responses < "$out"
while IFS= read -r line; do
    [[ -z "$line" || "$line" == \#* ]] && continue
    resp=${responses[$n]:-}
    n=$((n + 1))
    rest=$line
    while [ -n "$rest" ]; do
        part=${rest%% && *}
        if [[ "$rest" == *" && "* ]]; then rest=${rest#* && }; else rest=""; fi
        if [[ "$resp" != *"$part"* ]]; then
            echo "response $n: missing: $part"
            echo "  got: ${resp:0:400}"
            fail=1
        fi
    done
done < "$here/expected.txt"
if [ "${#responses[@]}" -ne "$n" ]; then
    echo "expected $n responses, got ${#responses[@]}"
    fail=1
fi
[ "$fail" -eq 0 ] && echo "mcp golden: $n responses as expected"
exit "$fail"
