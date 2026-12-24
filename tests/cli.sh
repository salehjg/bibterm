#!/bin/sh
# Uses the real programs the way a person would.
# Arguments: the folder with both programs, and how to connect: local, ssh or socket.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
bin=$1
mode=${2:-local}
PATH=$bin:$PATH
work=$(mktemp -d "$PWD/cli-XXXXXX")
trap 'stop_sshd; [ -z "${helpers:-}" ] || kill $helpers; rm -rf "$work"' EXIT
. "$here/sshd.sh"
cd "$work"
export HOME="$work/home" LC_ALL=C.UTF-8
unset XDG_CONFIG_HOME XDG_DATA_HOME BIBTERM_DATA
mkdir home

server_home=$HOME
[ $mode = local ] || server_home=$work/server
server() { HOME=$server_home "$@"; }  # what a person does while logged in there

step() { echo "- $1"; current=$1; }
fail() { echo "FAILED: $current: $1"; exit 1; }
has() { printf '%s\n' "$1" | grep -qF -- "$2" || fail "expected '$2' in: $1"; }
hasnt() { if printf '%s\n' "$1" | grep -qF -- "$2"; then fail "did not expect '$2' in: $1"; fi; }
refused() { if out=$("$@" 2>&1); then fail "should have been refused: $*"; fi; }

step "help and version need no data folder"
has "$(bibterm --help)" "bibliography"
bibterm --version > /dev/null
[ ! -e home/.local ] || fail "something was created"

step "choose a data folder"
server bibterm-engine init --data "$work/my data" > /dev/null
[ -f "my data/bibterm.db" ] || fail "no database"

if [ $mode != local ]; then
    step "connect through $mode"
    mkdir -p server/.local/bin
    ln -s "$bin/bibterm-engine" server/.local/bin/  # not in PATH there, as on many servers
    start_sshd "$work/ssh" "$server_home"
    if [ $mode = ssh ]; then
        has "$(bibterm connect testhost)" "Connected to testhost"
    else
        HOME=$server_home bibterm-engine --listen "$work/server.sock" &
        helpers=$!
        "$real_ssh" -F "$ssh_dir/config" -T -oRemoteCommand=none -oClearAllForwardings=no -N \
            -L "$work/client.sock:$work/server.sock" testhost 2> /dev/null &
        helpers="$helpers $!"
        for wait in 1 2 3 4 5 6 7 8 9 10; do [ -S client.sock ] && [ -S server.sock ] || sleep 0.2; done
        has "$(bibterm connect --socket client.sock)" "Connected to"
    fi
fi
has "$(bibterm check)" "all good"

step "import BibTeX"
cat > refs.bib <<'BIB'
@article{waskom2021, author = {Michael Waskom}, title = "seaborn: statistical data visualization", year = 2021, month = apr}
@inproceedings{muller99, author={M{\"u}ller, J{\"o}rg}, title={A {GPU} Study \& more}, year={1999}}
@article{broken, title = {never closed
BIB
out=$(bibterm add refs.bib --to HPC/GPU --tag imported)
has "$out" "added 2 items"
has "$out" "line 3"

step "add a file with an awkward name"
printf 'some content' > "draft: v1? \"a&b\" ü.pdf"
out=$(bibterm add "draft: v1? \"a&b\" ü.pdf" title="My draft" author="Jane Doe and Lee, Kim" date=2024-05 gpu-model=H100 --to HPC)
has "$out" "doe2024my"
bibterm attach doe2024my refs.bib > /dev/null
has "$(bibterm show doe2024my)" "refs.bib"

step "get it back unchanged"
mkdir out
bibterm get doe2024my -o out > /dev/null
cmp "draft: v1? \"a&b\" ü.pdf" "out/draft: v1? \"a&b\" ü.pdf" || fail "content differs"
refused bibterm get doe2024my -o out
has "$out" "already exists"

step "search"
has "$(bibterm search muller)" "muller99"
has "$(bibterm search gpu-model:h100)" "doe2024my"
out=$(bibterm search in:HPC -in:HPC/GPU)
has "$out" "doe2024my"
hasnt "$out" "muller99"
hasnt "$(bibterm ls -tag:imported)" "waskom2021"
has "$(bibterm ls 'seaborn OR draft')" "waskom2021"
has "$(bibterm --json search muller)" '"total": 1'
has "$(bibterm search muller --json)" '"total": 1'
bibterm search show count type > /dev/null || fail "words that are also commands"
has "$(bibterm count tag)" "imported"
refused bibterm search is:nonsense

step "edit"
bibterm set muller99 volume=7 title="A new title" > /dev/null
has "$(bibterm show muller99)" "A new title"
bibterm undo muller99 > /dev/null
hasnt "$(bibterm show muller99)" "A new title"
bibterm tag muller99 to-read --rm imported > /dev/null
has "$(bibterm search tag:to-read)" "muller99"
has "$(bibterm history muller99)" "A new title"
refused bibterm set muller99 type=nonsense
bibterm rm muller99
hasnt "$(bibterm ls)" "muller99"
bibterm undo muller99 > /dev/null
has "$(bibterm ls)" "muller99"

step "collections"
bibterm coll mv HPC/GPU Hardware/Accelerators
has "$(bibterm coll ls)" "  Accelerators"
has "$(bibterm search in:Hardware)" "waskom2021"
bibterm coll put "Two words" waskom2021 > /dev/null
has "$(bibterm search 'in:"Two words"')" "waskom2021"
bibterm coll drop "Two words" waskom2021 > /dev/null
bibterm coll rm "Two words"
hasnt "$(bibterm coll ls)" "Two words"

step "own types, libraries, searches and settings"
bibterm type add poster name=Poster extends=presentation fields=session,board > /dev/null
has "$(bibterm type show poster)" "board"
bibterm add title="Our poster" session=A1 --type poster > /dev/null
has "$(bibterm search type:poster)" "Our poster"
refused bibterm type rm poster
bibterm lib add Private > /dev/null
bibterm add title="Secret" --lib Private > /dev/null
has "$(bibterm search lib:Private)" "Secret"
bibterm saved add new "year:2020.." > /dev/null
has "$(bibterm search @new)" "waskom2021"
bibterm config set lookup-email=me > /dev/null
has "$(bibterm config ls)" "lookup-email"
refused bibterm config set key-file=/home/me/key

step "PDFs are read in the background, and can be searched"
bibterm config set lookup=off > /dev/null  # tests do not need the internet
cat > paper.pdf <<'EOF'
%PDF-1.4
1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj
2 0 obj <</Type/Pages/Count 1/Kids[4 0 R]>> endobj
3 0 obj <</Type/Font/Subtype/Type1/BaseFont/Helvetica>> endobj
4 0 obj <</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 3 0 R>>>>/Contents 5 0 R
  /Annots[<</Type/Annot/Subtype/Text/Rect[9 9 20 20]/Contents(check this)>>]>> endobj
5 0 obj <</Length 178>> stream
BT /F1 20 Tf 50 700 Td (A Study of Wombats in the Wild) Tj
/F1 10 Tf 0 -40 Td (Wombats produce cubes. Nobody expected that from an animal of this size.) Tj
0 -20 Td (Page one ends here.) Tj ET
endstream endobj
trailer <</Root 1 0 R>>
EOF
has "$(bibterm add paper.pdf --tag animals)" "anonstudy  A Study of Wombats in the Wild"
has "$(bibterm add paper.pdf)" "Already there"
has "$(bibterm add paper.pdf --again)" "anonstudya"
has "$(bibterm duplicates)" "anonstudya"
bibterm rm --forever anonstudya
for i in $(seq 50); do [ -n "$(bibterm search text:cubes)" ] && break; sleep 0.1; done
has "$(bibterm search text:cubes)" "anonstudy"
has "$(bibterm text anonstudy)" "Wombats produce cubes."
has "$(bibterm annotations anonstudy)" "check this"
refused bibterm add no-such-file.pdf
has "$out" "neither a file nor"

step "export BibTeX"
bibterm bib 'waskom2021 OR muller99' -o export.bib
grep -q '@inproceedings{muller99' export.bib || fail "entry is missing"
grep -qF 'Study \& more' export.bib || fail "not escaped"
has "$(bibterm bib --csl muller99)" '"type": "paper-conference"'

step "several clients at once"
clients=
for i in 1 2 3 4 5 6 7 8; do
    bibterm tag waskom2021 "parallel-$i" > /dev/null &
    clients="$clients $!"
done
wait $clients
[ "$(bibterm count tag tag:parallel-1 | grep -c parallel-)" = 8 ] || fail "a tag was lost"

step "move the data folder and use it there"
mv "my data" "moved elsewhere"
refused bibterm ls
has "$out" "there is no bibterm data in"
[ ! -e "my data" ] || fail "an empty data folder was created"
refused server bibterm-engine init --data "$work"
server bibterm-engine init --data "$work/moved elsewhere" > /dev/null
bibterm get doe2024my refs.bib -o copy.bib > /dev/null
cmp refs.bib copy.bib || fail "content differs"

step "the default data folder needs no preparation"
mkdir home2
HOME="$work/home2" bibterm add title="First" > /dev/null
[ -f home2/.local/share/bibterm/bibterm.db ] || fail "no database"

step "lose the database and rebuild it"
before=$(bibterm --json ls)
rm "moved elsewhere/bibterm.db"
refused bibterm ls
has "$out" "rebuild"
server bibterm-engine rebuild > /dev/null
[ "$before" = "$(bibterm --json ls)" ] || fail "something is different after the rebuild"
has "$(bibterm check)" "all good"

echo "all good"
