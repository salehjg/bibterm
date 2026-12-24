#!/bin/sh
# Two devices, one library: the situations of section 5 in the plan. Argument: the folder with both programs.
set -eu
PATH=$1:$PATH
work=$(mktemp -d "$PWD/devices-XXXXXX")
trap '[ -z "${engine:-}" ] || kill $engine; rm -rf "$work"' EXIT
cd "$work"
export LC_ALL=C.UTF-8
unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_STATE_HOME BIBTERM_DATA VISUAL EDITOR
mkdir server laptop desktop

step() { echo "- $1"; current=$1; }
fail() { echo "FAILED: $current: $1"; exit 1; }
has() { printf '%s\n' "$1" | grep -qF -- "$2" || fail "expected '$2' in: $1"; }
hasnt() { if printf '%s\n' "$1" | grep -qF -- "$2"; then fail "did not expect '$2' in: $1"; fi; }
refused() { if out=$("$@" 2>&1); then fail "should have been refused: $*"; fi; }
laptop() { HOME=$work/laptop "$@"; }
desktop() { HOME=$work/desktop "$@"; }

# An engine that can be switched off, which is what being offline looks like.
online() {
    HOME=$work/server bibterm-engine --listen "$work/engine.sock" &
    engine=$!
    for i in $(seq 50); do laptop bibterm connect --socket engine.sock > /dev/null 2>&1 && return; sleep 0.1; done
    fail "no engine"
}
offline() {
    kill $engine
    wait $engine 2> /dev/null || true
    engine=
}
# An editor that does what it is told: EDIT is a sed command.
cat > editor <<'EOF'
#!/bin/sh
[ -s "$1" ] || echo > "$1"
sed -i "$EDIT" "$1"
EOF
chmod +x editor
export EDITOR="$work/editor" EDIT=""

online
desktop bibterm connect --socket engine.sock > /dev/null
printf 'pdf, version 1' > paper.pdf
laptop bibterm add paper.pdf citekey=paper > /dev/null

step "notes"
EDIT='s/^$/first line/; $a middle\nlast line' laptop bibterm note paper > /dev/null
has "$(desktop bibterm search note:middle)" "paper"
has "$(EDIT='' laptop bibterm note paper)" "Nothing was changed"
[ "$(desktop bibterm --json versions paper notes.md | grep -c '"hash"')" = 1 ] || fail "an unchanged note was uploaded"
EDIT='s/last/very last/' desktop bibterm note paper > /dev/null
EDIT='s/middle/centre/' laptop bibterm note paper > /dev/null  # gets the newest text first
hasnt "$(laptop bibterm status)" "Conflict"
desktop bibterm get paper notes.md -o note1 > /dev/null
has "$(cat note1)" "centre"
has "$(cat note1)" "very last line"
EDIT='' laptop bibterm note paper empty.md > /dev/null
echo '#!/bin/sh' > nothing; chmod +x nothing
EDITOR=$work/nothing laptop bibterm note paper unwanted.md > /dev/null
hasnt "$(laptop bibterm show paper)" "unwanted.md"

step "reading and annotating a PDF"
pdf=$(laptop bibterm open paper --path 2> /dev/null)
cmp paper.pdf "$pdf" || fail "content differs"
laptop bibterm open paper --with 'printf " + laptop" >>' 2> /dev/null
has "$(laptop bibterm status)" "Waiting for bibterm sync: paper: paper.pdf"
has "$(laptop bibterm sync)" "Uploaded paper: paper.pdf"
hasnt "$(laptop bibterm status)" "Waiting"
[ "$(cat "$(desktop bibterm open paper --path 2> /dev/null)")" = "pdf, version 1 + laptop" ] || fail "the desktop has something else"
[ -z "$(laptop bibterm sync)" ] || fail "uploaded twice"

step "both change the PDF while the laptop is offline"
offline
has "$(laptop bibterm status)" "Not connected"
[ "$(laptop bibterm open paper --path 2> /dev/null)" = "$pdf" ] || fail "the copy is not available offline"
printf ' + train' >> "$pdf"
refused laptop bibterm sync
online
desktop bibterm open paper --with 'printf " + desktop" >>' 2> /dev/null
desktop bibterm sync > /dev/null
[ "$(laptop bibterm open paper --path 2> /dev/null)" = "$pdf" ] || fail "another copy"
has "$(cat "$pdf")" "train"  # not replaced by the newer version from the server
has "$(laptop bibterm sync)" "both versions are kept"
has "$(desktop bibterm status)" "Conflict: paper: paper.pdf"
has "$(desktop bibterm search is:conflict)" "paper"
refused desktop bibterm resolve paper --pick zzz
[ "$(desktop bibterm versions paper paper.pdf | grep -c CONFLICT)" = 2 ] || fail "not two versions in conflict"
version=$(desktop bibterm versions paper paper.pdf | grep CONFLICT | head -1 | cut -d' ' -f3)
desktop bibterm resolve paper --pick "$version" > /dev/null
hasnt "$(desktop bibterm status)" "Conflict"
desktop bibterm get paper paper.pdf -o now > /dev/null
has "$(cat now)" "desktop"  # which came first
[ "$(desktop bibterm versions paper paper.pdf | wc -l)" = 6 ] || fail "a version is gone"

step "keep both"
laptop bibterm open paper --with 'printf " A" >>' 2> /dev/null
desktop bibterm open paper --with 'printf " B" >>' 2> /dev/null
laptop bibterm sync > /dev/null
desktop bibterm sync > /dev/null
has "$(laptop bibterm resolve paper --keep-both)" "paper ("
hasnt "$(laptop bibterm status)" "Conflict"

step "both change the same note in different places"
laptop bibterm note paper > /dev/null
laptop bibterm note paper empty.md > /dev/null  # another note, which must not be mixed up with the usual one
offline
EDIT='1s/$/, from the laptop/' laptop bibterm note paper > /dev/null 2> message
has "$(cat message)" "kept on this machine"
has "$(cat message)" "paper: notes.md"
online
EDIT='$s/$/, from the desktop/' desktop bibterm note paper > /dev/null
laptop bibterm sync > /dev/null
has "$(laptop bibterm resolve paper)" "fit together"
desktop bibterm get paper notes.md -o note2 > /dev/null
has "$(cat note2)" "from the laptop"
has "$(cat note2)" "from the desktop"
hasnt "$(laptop bibterm status)" "Conflict"

step "both change the same line of a note"
offline
EDIT='1s/.*/laptop text/' laptop bibterm note paper > /dev/null 2>&1
online
EDIT='1s/.*/desktop text/' desktop bibterm note paper > /dev/null
laptop bibterm sync > /dev/null
EDIT=''
refused desktop bibterm resolve paper  # the marks are still there
refused desktop bibterm sync
has "$out" "marks"
EDIT='/^<<<<<<<\|^=======\|^>>>>>>>/d' desktop bibterm resolve paper > /dev/null
laptop bibterm get paper notes.md -o note3 > /dev/null
has "$(cat note3)" "laptop text"
has "$(cat note3)" "desktop text"
hasnt "$(cat note3)" "<<<<"
hasnt "$(laptop bibterm status)" "Conflict"

step "a new note without a connection"
offline
refused laptop bibterm note unknown
has "$out" "no engine"
EDIT='s/^$/written on a train/' laptop bibterm note paper travel.md > /dev/null 2>&1
online
laptop bibterm sync > /dev/null
has "$(desktop bibterm search note:train)" "paper"

step "a file that was removed while somebody edited it"
printf 'x' > extra.txt
laptop bibterm attach paper extra.txt > /dev/null
laptop bibterm open paper extra.txt --with 'printf " edited" >>' 2> /dev/null
desktop bibterm detach paper extra.txt
refused laptop bibterm sync
has "$out" "Your copy stays at"
desktop bibterm undo paper > /dev/null
has "$(laptop bibterm sync)" "Uploaded paper: extra.txt"

step "cleaning up keeps what was not uploaded"
printf 'unsaved' >> "$pdf"
offline
refused laptop bibterm sync --clean
has "$(cat "$pdf")" "unsaved"
online
laptop bibterm sync --clean > /dev/null
laptop bibterm sync --clean > /dev/null
[ ! -e "$pdf" ] || fail "an unchanged copy was left"
has "$(laptop bibterm check)" "all good"

echo "all good"
