#!/usr/bin/env bash
# Copies this folder to the server and builds it there.
#   ./deploy.sh          copy and build
#   ./deploy.sh --wipe   afterwards also delete everything in the library on the server;
#                        it shows what is there and asks you to type a few words first
set -euo pipefail

host=darkserv
parent=/workspace/02_ws

case "$*" in
    "") wipe=no ;;
    --wipe) wipe=yes ;;
    *) echo "usage: $0 [--wipe]" >&2; exit 2 ;;
esac

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
there=$parent/$(basename "$here")

echo "Copying to $host:$there"
# "$here" has no slash at the end, so --delete only reaches into the copy, never into the folders beside it.
# Changed files get the present time (no -t), so that make always sees them. The server keeps its own build.
rsync -rlpc --delete --exclude='/*/build*/' "$here" "$host:$parent/"

echo "Building"
ssh "$host" "cd '$there' && cmake -B build -DBIBTERM_TESTS=OFF && cmake --build build -j8"
echo "Built. To install it there: ssh $host 'cmake --install $there/build --prefix ~/.local'"

if [[ $wipe == yes ]]; then
    ssh -t "$host" "'$there/build/bibterm' data wipe"
fi
