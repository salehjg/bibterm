#!/usr/bin/env bash
# Copies this folder to another machine and builds it there.
#   ./push.to.sh MACHINE          copy and build
#   ./push.to.sh MACHINE --wipe   afterwards also delete everything in the library on that machine;
#                                 it shows what is there and asks you to type a few words first
set -euo pipefail

# Where this folder goes on each machine. MACHINE is whatever works with: ssh MACHINE
declare -A parents=(
    [darkserv]=/workspace/02_ws
)

fail() {
    echo "push.to.sh: $1" >&2
    echo "usage: ./push.to.sh MACHINE [--wipe]    machines: ${!parents[*]}" >&2
    exit 2
}

machine= wipe=no
for argument; do
    case $argument in
        --wipe) wipe=yes ;;
        -*) fail "unknown option $argument" ;;
        *) [[ -z $machine ]] || fail "only one machine at a time"
           machine=$argument ;;
    esac
done
[[ -n $machine ]] || fail "say which machine"
parent=${parents[$machine]-}
[[ -n $parent ]] || fail "no path is defined for '$machine'; add it to the list at the top of this script"

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
there=$parent/$(basename "$here")

echo "Copying to $machine:$there"
# "$here" has no slash at the end, so --delete only reaches into the copy, never into the folders beside it.
# Changed files get the present time (no -t), so that make always sees them. The machine keeps its own build.
rsync -rlpc --delete --exclude='/*/build*/' "$here" "$machine:$parent/"

echo "Building"
ssh "$machine" "cd '$there' && cmake -B build -DBIBTERM_TESTS=OFF && cmake --build build -j8"
echo "Built. To install it there: ssh $machine 'cmake --install $there/build --prefix ~/.local'"

if [[ $wipe == yes ]]; then
    ssh -t "$machine" "'$there/build/bibterm' data wipe"
fi
