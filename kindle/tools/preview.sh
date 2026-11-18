#!/bin/sh
# Desktop preview at Kindle Paperwhite 5 resolution (1236x1648) on a virtual X screen.
#   tools/preview.sh --login-only            sign in once (EREOL_CARD + EREOL_PIN[_FILE])
#   tools/preview.sh --shot DIR --steps ...  screenshots, see src/main.cpp
cd "$(dirname "$0")/.." || exit 1
: "${HOME:=$(getent passwd "$(id -u)" | cut -d: -f6)}"; export HOME
PATH="/nix/var/nix/profiles/default/bin:$PATH"
exec nix develop --command xvfb-run -a -s "-screen 0 1236x1648x24 -dpi 300" ./build/ereolen "$@"
