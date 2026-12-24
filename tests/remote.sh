#!/bin/sh
# What can only go wrong over a real connection. Argument: the folder with both programs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
bin=$1
PATH=$bin:$PATH
work=$(mktemp -d "$PWD/remote-XXXXXX")
trap 'stop_sshd; [ -z "${helpers:-}" ] || kill $helpers 2> /dev/null || true; rm -rf "$work"' EXIT
. "$here/sshd.sh"
cd "$work"
export HOME="$work/home" LC_ALL=C.UTF-8
unset XDG_CONFIG_HOME XDG_DATA_HOME BIBTERM_DATA
mkdir -p home server/.local/bin
start_sshd "$work/ssh" "$work/server"

step() { echo "- $1"; current=$1; }
fail() { echo "FAILED: $current: $1"; exit 1; }
has() { printf '%s\n' "$1" | grep -qF -- "$2" || fail "expected '$2' in: $1"; }
refused() { if out=$("$@" 2>&1); then fail "should have been refused: $*"; fi; }
wait_for() { for i in $(seq 100); do "$@" && return; sleep 0.1; done; fail "waited too long for: $*"; }

step "a server without bibterm, and one that does not exist"
refused bibterm connect testhost
has "$out" "bibterm-engine is not installed on testhost"
refused bibterm connect nowhere.invalid
has "$out" "ssh cannot connect to nowhere.invalid"
[ ! -e home/.config/bibterm/client.json ] || fail "a connection that does not work was saved"

step "a data folder of its own, with an awkward name, through every shell there is"
data="$work/it's my \$data"
ln -s "$bin/bibterm-engine" server/.local/bin/
bibterm-engine --data "$data" init > /dev/null
rm -r home/.config  # the client must not find it by itself
for shell in sh bash dash zsh fish ksh tcsh; do
    command -v $shell > /dev/null || continue
    out=$(TEST_SHELL=$shell bibterm connect testhost --data "$data") || fail "$shell"
    echo "  $shell"
done
bibterm add title="Shared" citekey=shared > /dev/null
has "$(bibterm --data "$data" ls)" "shared"
[ ! -e server/.local/share/bibterm ] || fail "it went to the default folder instead"

step "a large file there and back"
head -c 40000000 /dev/urandom > large.pdf
bibterm add large.pdf citekey=large > /dev/null
bibterm get large -o back.pdf > /dev/null
cmp large.pdf back.pdf || fail "content differs"

step "the connection breaks during an upload"
uploading() { [ -n "$(ls "$data/files/tmp")" ]; }
idle() { ! uploading; }
truncate -s 3G huge.pdf  # takes no space, and is cut off long before the end
bibterm add huge.pdf citekey=huge > /dev/null 2>&1 &
client=$!
wait_for uploading
pkill -P $client  # its ssh
if wait $client; then fail "the client did not notice"; fi
wait_for idle
refused bibterm show huge
has "$(bibterm check)" "all good"

step "many clients, while engines and connections are killed"
for client in 1 2 3 4 5 6; do
    for i in $(seq 1000); do
        key=par-$client-$i
        if bibterm add title="Parallel" citekey=$key > /dev/null 2>&1; then echo $key >> confirmed; fi
        [ ! -e enough ] || break
    done &
    helpers="${helpers:-} $!"
done
killed= stop=$(($(date +%s) + 20))
touch confirmed
while { [ ${#killed} -lt 40 ] || [ "$(wc -l < confirmed)" -lt 40 ]; } && [ "$(date +%s)" -lt $stop ]; do
    [ "$(wc -l < confirmed)" -ge 40 ] || sleep 0.0$(shuf -i 1-5 -n 1)  # give a slow build a chance
    # The engines of this test only: their command line has its data folder in it.
    pkill -9 -f "bibterm-engine --stdio --data $work" && killed=${killed}x
done
touch enough
wait $helpers || true
helpers=
bibterm --json ls --limit -1 > all.json
while read -r key; do grep -q "\"$key\"" all.json || fail "$key was confirmed and is lost"; done < confirmed
echo "  $(wc -l < confirmed) confirmed items, ${#killed} engines killed"
[ "$(wc -l < confirmed)" -ge 40 ] && [ ${#killed} -ge 40 ] || fail "too little happened"
has "$(bibterm check)" "all good"

step "one client sees what another does"
bibterm watch > seen &
helpers=$!
wait_for pgrep -P $helpers > /dev/null
tagged() { bibterm tag shared "try-$(wc -c < seen)" > /dev/null; grep -q "item shared" seen; }
wait_for tagged
kill $helpers
helpers=

step "with a shared ssh connection (ControlMaster)"
cp ssh/config ssh/config.plain
printf '  ControlMaster auto\n  ControlPersist 60\n  ControlPath "%s/c"\n' "$work/ssh" >> ssh/config
has "$(timeout 10 bibterm ls shared)" "shared"  # the output ends although the shared connection stays open
has "$(timeout 10 bibterm ls shared)" "shared"
ssh -O exit testhost 2> /dev/null || fail "the connection was not shared"
mv ssh/config.plain ssh/config

step "the socket belongs to one user and one engine"
bibterm-engine --data "$data" --listen "$work/engine.sock" &
helpers=$!
wait_for test -S engine.sock
[ "$(stat -c %a engine.sock)" = 600 ] || fail "others can use the socket"
refused bibterm-engine --data "$data" --listen "$work/engine.sock"
bibterm connect --socket engine.sock > /dev/null
has "$(bibterm ls shared)" "shared"
refused bibterm connect --socket engine.sock --data elsewhere
kill -9 $helpers
wait $helpers 2> /dev/null || true
refused bibterm ls
has "$out" "no engine is listening"
bibterm-engine --data "$data" --listen "$work/engine.sock" &  # the old socket file is still there
helpers=$!
wait_for bibterm connect > /dev/null 2>&1

step "back to this machine"
has "$(bibterm connect --local)" "this machine"
has "$(bibterm connect)" "this machine"

echo "all good"
