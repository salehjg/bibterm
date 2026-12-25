#!/bin/sh
# Uses the real programs the way a person would.
# Arguments: the folder with both programs, and how to connect: local, ssh or socket.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/common.sh"
bin=$1
mode=${2:-local}
PATH=$bin:$PATH
work=$(mktemp -d "$PWD/cli-XXXXXX")
trap 'stop_sshd; clean_up' EXIT
. "$here/sshd.sh"
cd "$work"
export HOME="$work/home"
mkdir home

server_home=$HOME
[ $mode = local ] || server_home=$work/server
server() { HOME=$server_home "$@"; }  # what a person does while logged in there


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
make_pdf paper.pdf "A Study of Wombats in the Wild" "Wombats produce cubes. Nobody expected that from an animal of this size."
has "$(bibterm add paper.pdf --tag animals)" "A Study of Wombats in the Wild · other  anonstudy"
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

step "a value longer than any file name"
bibterm add title="Long" citekey=long abstract="$(seq -s " and " 200)" > /dev/null
has "$(bibterm show long)" "199 and 200"
bibterm rm long --forever

step "a whole folder"
mkdir -p "shelf/deep er" shelf/.hidden shelf/folder.pdf
make_pdf "shelf/one.pdf" "The first of the shelf" "It is about ravens."
make_pdf "shelf/deep er/two.PDF" "The second of the shelf" "It is about crows."
cp shelf/one.pdf "shelf/deep er/again.pdf"
cp shelf/one.pdf shelf/.hidden/no.pdf
echo text > shelf/readme.txt
out=$(bibterm add shelf --to Shelf 2>&1)
has "$out" "Found 3 PDFs in shelf; other files, left out: 1"
has "$out" "3 files: 2 new, 1 already there"
[ "$(bibterm --json ls in:Shelf | grep -c '"citekey"')" = 2 ] || fail "not two items"
has "$(bibterm add shelf 2>&1)" "3 files: 3 already there"
refused bibterm add shelf/.hidden/none
mkdir empty
refused bibterm add empty
has "$out" "there is no PDF in empty"

step "one item of two"
bibterm add title="Twice, the one that stays" citekey=stays > /dev/null
bibterm add title="Twice, the one that goes" citekey=goes date=1999 --tag moved > /dev/null
out=$(bibterm merge goes stays)
has "$out" "1999"
has "$out" "moved"
hasnt "$(bibterm ls)" "the one that goes"
has "$(bibterm ls is:trashed)" "the one that goes"

step "settings say what they mean"
out=$(bibterm config ls)
has "$out" "ocr = off  (default)"
has "$out" "Languages of scanned pages"
has "$(bibterm --json config ls)" '"kind": "choice"'

step "the data folder"
out=$(bibterm data)
has "$out" "Data folder  "
has "$out" "Last backup  none yet"
folder=$(bibterm --json data | sed -n 's/^ *"path": "\(.*\)",*$/\1/p')
count=$(bibterm --json data | sed -n 's/^ *"items": \([0-9]*\).*/\1/p')
refused bibterm data new "$folder"
has "$out" "already contains something"
refused bibterm data use "$work"
has "$out" "there is no bibterm data in"
bibterm data new "$work/a second library" > /dev/null
has "$(bibterm data)" "Items        0"
bibterm config set lookup=off > /dev/null  # it has settings of its own
echo "in the second library" > second.txt
bibterm add second.txt title="Second" citekey=second > /dev/null
out=$(bibterm data move "$work/a third place")
has "$out" "Moved 1 items and 1 files, and checked them."
has "$out" "Data folder  $work/a third place"
bibterm get second -o second-again.txt > /dev/null
cmp second.txt second-again.txt || fail "the file is different after the move"
refused bibterm data move "$folder"
has "$out" "already contains something"
refused bibterm data use "$work/a second library"
has "$out" "moved.json"
has "$(bibterm data use "$folder")" "Items        $count"
[ "$(bibterm --json data | sed -n 's/^ *"path": "\(.*\)",*$/\1/p')" = "$folder" ] || fail "not back in the first one"

step "delete everything"
bibterm data new "$work/to be deleted" > /dev/null
bibterm config set lookup=off > /dev/null
bibterm add second.txt title="Second" citekey=second --to A/B > /dev/null
bibterm add title="Third" citekey=third > /dev/null
bibterm rm third > /dev/null
EDITOR=true bibterm open second > /dev/null 2>&1 || true
bibterm backup "$work/kept" > /dev/null
refused bibterm data wipe < /dev/null
has "$out" "Items    2, 1 of them in the trash"
has "$out" ", $work/to be deleted"
has "$out" "Backup   from today. Backups stay"
has "$out" "To delete all this, type: delete 2 items"
has "$out" "nothing was deleted"
echo "yes" > typed
refused bibterm data wipe < typed
has "$out" "nothing was deleted. The words for deleting everything here are: delete 2 items"
has "$(bibterm data)" "Items        1"
echo " delete 2 items " > typed
out=$(bibterm data wipe < typed 2>&1)
has "$out" "Everything was deleted. The library is empty now."
has "$out" "bibterm restore '$work/kept'"
has "$(bibterm data)" "Items        0"
hasnt "$(bibterm coll ls)" "A"
hasnt "$(bibterm ls is:trashed)" "Third"
bibterm restore "$work/kept" > /dev/null
has "$(bibterm ls)" "Second"
has "$(bibterm check)" "all good"
bibterm data use "$folder" > /dev/null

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

step "take over a library of Papis"
mkdir -p papis/topic/one
printf 'title: Taken over\nauthor: Roe, Jo\nyear: 2001\nref: roe2001\ntype: book\nfiles:\n- a.txt\n- lost.pdf\n' > papis/topic/one/info.yaml
echo "a file" > papis/topic/one/a.txt
has "$(bibterm migrate papis papis --dry-run)" "Would be taken over from Papis: 1 items, 1 files"
refused bibterm show roe2001
out=$(bibterm migrate papis papis)
has "$out" "Taken over from Papis: 1 items, 1 files, 0 notes, 1 collections"
has "$out" "file is missing: topic/one/lost.pdf"
has "$(bibterm migrate papis papis)" "Already here, and not touched: 1 items"
has "$(bibterm ls in:topic)" "roe2001"
bibterm get roe2001 -o taken.txt > /dev/null
cmp taken.txt papis/topic/one/a.txt || fail "the file differs"
refused bibterm migrate zotero papis
has "$out" "there is no zotero.sqlite"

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
