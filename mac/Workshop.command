#!/bin/sh
# Launch the local build with the currently enabled playset. --check only previews the choice.
set -eu
cd "$(dirname "$0")/.."
exec python3 -B mac/scripts/play.py --mod-aware "$@"
