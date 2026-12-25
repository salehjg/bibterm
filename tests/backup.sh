#!/bin/sh
# A library is backed up, moves to another server with another user and path, gets damaged and is repaired.
# Argument: the folder with both programs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/common.sh"
PATH=$1:$PATH
work=$(mktemp -d "$PWD/backup-XXXXXX")
trap clean_up EXIT
cd "$work"
old="$work/home/anna/old place"
new="$work/srv/new"
mkdir -p home/anna srv/ben usb
anna() { HOME=$work/home/anna "$@"; }
ben() { HOME=$work/srv/ben "$@"; }
snapshots() { bibterm backup --list "$1" | wc -l; }
contents() { (cd "$1/files" && find . -type f -path './??/*' | sort); }
one_of() { echo "$1/files/$(contents "$1" | sed -n "$2p" | cut -c3-)"; }
damage() { printf 'X' | dd of="$1" bs=1 seek=3 conv=notrunc 2> /dev/null; }

step "fill a library"
anna bibterm-engine init --data "$old" > /dev/null
anna bibterm config set lookup=off color=blue > /dev/null
anna bibterm type add poster name=Poster extends=presentation fields=session > /dev/null
anna bibterm saved add recent 'year:2020..' > /dev/null
make_pdf first.pdf "The First Paper" "It is about otters."
make_pdf second.pdf "The Second Paper" "It is about beavers."
anna bibterm add first.pdf citekey=first --to HPC/GPU --tag read > /dev/null
anna bibterm add second.pdf citekey=second type=poster > /dev/null
anna bibterm add title="No file" citekey=nofile > /dev/null
anna bibterm set nofile year=2021 my-field=ünïcode > /dev/null
echo "one" > notes.md
anna bibterm attach first notes.md > /dev/null
echo '#!/bin/sh
echo two >> "$1"' > editor
chmod +x editor
EDITOR=$work/editor anna bibterm note first notes.md > /dev/null
echo "gone" > gone.txt
anna bibterm attach second gone.txt > /dev/null
anna bibterm detach second gone.txt
anna bibterm add title="In the trash" citekey=trashed > /dev/null
anna bibterm rm trashed > /dev/null
has "$(anna bibterm status)" "There is no backup yet"

step "places that are no good for a backup"
refused anna bibterm backup "$old/backup"
[ ! -e "$old/backup" ] || fail "something was created"
ln -s "$old" link
refused anna bibterm backup link/files/backup
refused anna bibterm backup home
has "$out" "other files"
mkdir -p usb/other && touch usb/other/holiday.jpg
refused anna bibterm backup usb/other

step "back up"
has "$(anna bibterm backup usb/backup)" "4 items, 5 files"
has "$(anna bibterm status)" "Last backup: 20"
[ "$(contents "$old")" = "$(contents usb/backup)" ] || fail "other contents"
echo "more" > more.txt
anna bibterm attach nofile more.txt > /dev/null
touch before
anna bibterm backup usb/backup > /dev/null
[ "$(find usb/backup/files -type f -newer before | wc -l)" = 1 ] || fail "copied more than what is new"
[ "$(snapshots usb/backup)" = 2 ] || fail "not two snapshots"

step "restore under another path and user"
ben bibterm-engine init --data "$new" > /dev/null
ben bibterm config set lookup=on > /dev/null  # settings do not count as use
has "$(ben bibterm restore usb/backup)" "Restored 3 items"
everything() {
    for what in "ls" "ls is:trashed" "history first" "history nofile" "history trashed" "versions first" "coll ls" "type ls" \
        "saved ls" "lib ls" "config ls" "count tag"; do
        "$1" bibterm --json $what
    done
    "$1" bibterm bib
}
everything anna > anna.txt
everything ben > ben.txt
cmp anna.txt ben.txt || fail "something is different"
grep -q ünïcode ben.txt || fail "nothing was compared"
[ "$(contents "$old")" = "$(contents "$new")" ] || fail "other contents"
has "$(ben bibterm check)" "all good"
has "$(ben bibterm status)" "There is no backup yet"
ben bibterm get second second.pdf -o again.pdf > /dev/null
cmp second.pdf again.pdf
for i in $(seq 50); do [ -n "$(ben bibterm search text:beavers)" ] && break; sleep 0.1; done
has "$(ben bibterm search text:beavers)" "second"
if grep -raqF -e "old place" -e "home/anna" "$new" usb/backup; then fail "the old path is still there"; fi

step "nothing is overwritten"
refused ben bibterm restore usb/backup
has "$out" "in use"
cmp anna.txt ben.txt

step "restore beside the library in use"
before=$(anna bibterm --json ls)
out=$(anna bibterm restore usb/backup --into "$work/beside")
has "$out" "and checked it: all good"
has "$out" "bibterm data use '$work/beside'"
[ "$(anna bibterm --json ls)" = "$before" ] || fail "the library in use has changed"
[ "$(anna bibterm --data "$work/beside" --json ls)" = "$before" ] || fail "something is different"
refused anna bibterm restore usb/backup --into "$work/beside"  # it is not new any more
mkdir usb/nothing
refused anna bibterm restore usb/nothing --into "$work/never"
[ ! -e "$work/never" ] || fail "a folder was created for nothing"

step "the folder for backups is remembered"
has "$(anna bibterm backup)" "4 items"
has "$(anna bibterm backup --list)" "4 items"
refused ben bibterm --data "$work/beside" backup --list
has "$out" "say where the backup should go"

step "an older snapshot"
first=$(bibterm backup --list usb/backup | head -1 | cut -d' ' -f1)
HOME=$work/srv/older bibterm restore usb/backup --snapshot "$first" > /dev/null
has "$(HOME=$work/srv/older bibterm check)" "4 items and 4 files: all good"

step "damaged and missing files come back from the backup"
damage "$(one_of "$new" 1)"
rm "$(one_of "$new" 2)"
refused ben bibterm check
has "$out" "2 left"
has "$out" "--repair-from"
has "$(ben bibterm check --repair-from usb/backup)" "0 left"
has "$(ben bibterm check)" "all good"

step "damage does not get into the backup"
damage "$(one_of "$old" 1)"
refused anna bibterm backup usb/fresh
has "$out" "damaged or missing"
anna bibterm set nofile year=2022 > /dev/null
anna bibterm backup usb/backup --keep 1 > /dev/null  # has a good copy already, and does not need the damaged one
[ "$(snapshots usb/backup)" = 1 ] || fail "not one snapshot"
anna bibterm check --repair-from usb/backup > /dev/null
damage "$(one_of usb/backup 1)"
anna bibterm backup usb/backup --verify > /dev/null
damage "$(one_of "$old" 1)"
anna bibterm check --repair-from usb/backup > /dev/null
for database in usb/backup/snapshots/*/bibterm.db; do damage "$database"; done
HOME=$work/srv/third refused bibterm restore usb/backup
has "$out" "damaged"

step "backups of a library that was deleted stay, also if the next one goes to the same folder"
export HOME=$work/srv/deleted
bibterm add title="Before" > /dev/null
bibterm backup usb/same --keep 1 > /dev/null
echo "delete 1 item" | bibterm data wipe > /dev/null 2>&1
bibterm add title="After" > /dev/null
refused bibterm backup  # it is not known for this new library
bibterm backup usb/same --keep 1 > /dev/null
bibterm backup usb/same --keep 1 > /dev/null
[ "$(snapshots usb/same)" = 2 ] || fail "not one of each"
bibterm restore usb/same --snapshot "$(bibterm backup --list usb/same | head -1 | cut -d' ' -f1)" --into "$work/srv/again" > /dev/null
has "$(bibterm --data "$work/srv/again" ls)" "Before"

step "a backup that was killed at once can be repeated"
mkdir usb/atonce
touch usb/atonce/.bibterm-probe-abc usb/atonce/.bibterm-probe-abc.def
anna bibterm backup usb/atonce > /dev/null
[ "$(snapshots usb/atonce)" = 1 ] || fail "not one snapshot"
[ -z "$(find usb/atonce -maxdepth 1 -name '.?*')" ] || fail "leftovers"

step "an interrupted backup never looks complete"
head -c 40000000 /dev/urandom > big
anna bibterm attach nofile big > /dev/null
interrupted=0
for delay in 0.01 0.02 0.03 0.05 0.08 0.12; do
    HOME=$work/home/anna bibterm backup usb/interrupted > /dev/null 2>&1 &  # not anna(), or only a shell is killed
    sleep $delay
    kill -9 $! 2> /dev/null || true
    code=0
    wait $! 2> /dev/null || code=$?
    [ $code != 137 ] || interrupted=$((interrupted + 1))
    if [ -d usb/interrupted/snapshots ] && [ "$(snapshots usb/interrupted)" != 0 ]; then
        HOME=$work/srv/after$delay bibterm restore usb/interrupted > /dev/null
        has "$(HOME=$work/srv/after$delay bibterm check)" "all good"
    fi
done
[ $interrupted -gt 0 ] || fail "nothing was interrupted"
anna bibterm backup usb/interrupted > /dev/null
[ -z "$(find usb/interrupted -name '*.part-*' -o -name '.?*')" ] || fail "leftovers"
[ "$(contents "$old")" = "$(contents usb/interrupted)" ] || fail "other contents"

step "an interrupted restore can be repeated, and harms nothing"
before=$(anna bibterm --json ls) interrupted=0
for delay in 0.02 0.05 0.08 0.12 0.18; do
    HOME=$work/home/anna bibterm restore usb/interrupted --into "$work/again" > /dev/null 2>&1 &
    sleep $delay
    kill -9 $! 2> /dev/null || true
    code=0
    wait $! 2> /dev/null || code=$?
    [ $code != 137 ] || interrupted=$((interrupted + 1))
    [ "$(anna bibterm --json ls)" = "$before" ] || fail "the library in use has changed"
    [ $code = 137 ] || rm -rf "$work/again"
done
[ $interrupted -gt 0 ] || fail "nothing was interrupted"
for i in $(seq 30); do  # the engine of the last one may still be busy with it
    out=$(anna bibterm restore usb/interrupted --into "$work/again" 2>&1) && break
    [ "$(anna bibterm --data "$work/again" --json ls 2> /dev/null)" != "$before" ] || { out="all good"; break; }
    sleep 0.2
done
has "$out" "all good"
[ "$(anna bibterm --data "$work/again" --json ls)" = "$before" ] || fail "something is different"

step "back up while others write"
for writer in 1 2 3 4; do
    (for i in $(seq 30); do
        echo "$writer $i" > "w$writer"
        anna bibterm add "w$writer" title="Item $writer $i" citekey="w$writer-$i" > /dev/null || exit 1
        echo "$i" > "done$writer"
    done) &
    writers="${writers:-} $!"
done
for i in 1 2 3; do anna bibterm backup usb/busy > /dev/null; done
for writer in $writers; do wait $writer || fail "a writer was disturbed"; done
number=0
for snapshot in $(bibterm backup --list usb/busy | cut -d' ' -f1); do
    number=$((number + 1))
    HOME=$work/srv/busy$number bibterm restore usb/busy --snapshot "$snapshot" > /dev/null
    has "$(HOME=$work/srv/busy$number bibterm check)" "all good"
done
[ $number = 3 ] || fail "not three snapshots"

step "prune"
has "$(anna bibterm prune < /dev/null)" "first: notes.md, version of"
hasnt "$(anna bibterm prune < /dev/null)" "Removed"
anna bibterm prune --yes > /dev/null
[ -n "$(contents "$old" | head -1)" ] || fail "everything is gone"
has "$(anna bibterm prune --yes)" "Nothing to remove"  # the old contents are still new
count=$(contents "$old" | wc -l)
find "$old/files" -type f -exec touch -d '2 days ago' {} +
has "$(anna bibterm prune --yes)" "2 contents that nothing uses"
[ $(($(contents "$old" | wc -l) + 2)) = "$count" ] || fail "removed something else"
has "$(anna bibterm check)" "all good"
has "$(anna bibterm --json versions first notes.md | grep -c '"hash"')" 1
refused anna bibterm undo first
has "$out" "removed by prune"
anna bibterm backup usb/backup2 > /dev/null

step "export"
anna bibterm add title="Odd names" 'citekey=smith:2020/a' > /dev/null
anna bibterm attach smith:2020/a more.txt > /dev/null
has "$(anna bibterm export tree -title:item -title:trash)" "Exported 4 items"
cmp tree/first/first.pdf first.pdf
cmp tree/smith_2020_a/more.txt more.txt
grep -q 'smith:2020/a' tree/library.bib
grep -q ünïcode tree/library.json
refused anna bibterm export tree

echo "all good"
