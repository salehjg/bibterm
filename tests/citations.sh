#!/bin/sh
# Works that cite an item on the command line, with a fake OpenAlex. Argument: the folder with the programs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/common.sh"
PATH=$1:$PATH
work=$(mktemp -d "$PWD/citations-XXXXXX")
trap clean_up EXIT
cd "$work"
HOME=$work
export HOME

step "list them"
fake_server my-secret > address &
helpers=$!
for i in $(seq 50); do [ "$(wc -l < address)" = 2 ] && break; sleep 0.1; done
bibterm config set lookup=off openalex_url="$(tail -1 address)" > /dev/null
bibterm add title="The cited one" doi=10.1000/cited citekey=cited --to HPC > /dev/null
unset OPENALEX_API_KEY
refused bibterm citing cited
has "$out" "OPENALEX_API_KEY"
export OPENALEX_API_KEY=my-secret
out=$(bibterm citing cited --limit 120 < /dev/null)
has "$out" " 120. Work 119 about weather · 2022 · van Test · journal article"
has "$out" "120 shown of 250"
has "$(bibterm references cited < /dev/null)" "0 shown of 0"

step "add some to a collection, and they are left out from then on"
has "$(bibterm citing cited solvers --to HPC/New --limit 3 --all)" "Work 6 about solvers"
[ "$(bibterm --json ls in:HPC/New | grep -c '"citekey"')" = 3 ] || fail "not three items"
out=$(bibterm citing cited solvers --to HPC --limit 2 < /dev/null)
has "$out" "   1. Work 9 about solvers · 2026 · van Test"
has "$out" "left out 3 that are here already"
has "$(bibterm citing cited solvers --to Else --limit 2 < /dev/null)" "in the library as"
bibterm citing cited solvers --to Else --limit 2 --all > /dev/null
[ "$(bibterm --json ls | grep -c '"citekey"')" = 4 ] || fail "something was added twice"
has "$(bibterm coll ls)" "Else  2"

step "sort them"
has "$(bibterm citing cited --sort author --limit 1 < /dev/null)" "· Li ·"
has "$(bibterm ls --sort=-title | head -1)" "Work"

step "an item without files opens its web page"
[ "$(bibterm open cited --with echo 2> /dev/null)" = "https://doi.org/10.1000/cited" ] || fail "not its DOI"

step "the key is not stored"
if grep -rqa "my-secret" .local; then fail "the key is in the data"; fi

step "the full-screen frontend starts, shows something and ends"
refused bibterm-tui < /dev/null
has "$out" "needs a terminal"
if command -v script > /dev/null; then
    (sleep 1; printf q; sleep 1) | TERM=xterm timeout 20 script -qec "stty cols 100 rows 30; bibterm-tui" /dev/null > screen
    has "$(cat screen)" "All items"
    has "$(cat screen)" "The cited one"
    # While the editor is open, the screen is not there. What happens in the meantime must not be lost.
    printf '#!/bin/sh\nbibterm add title=Meanwhile > /dev/null\nsleep 1\n' > editor
    chmod +x editor
    (sleep 1; printf le; sleep 3; printf q; sleep 1) |
        EDITOR=$work/editor TERM=xterm timeout 20 script -qec "stty cols 100 rows 30; bibterm-tui" /dev/null > screen
    has "$(cat screen)" "Meanwhile"
    has "$(cat screen)" "Nothing was changed"
fi

echo "all good"
