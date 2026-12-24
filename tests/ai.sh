#!/bin/sh
# Questions, summaries and tags on the command line, with a fake server. Argument: the folder with the programs.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/common.sh"
PATH=$1:$PATH
work=$(mktemp -d "$PWD/ai-XXXXXX")
trap clean_up EXIT
cd "$work"
HOME=$work
export HOME

prepared() {
    for i in $(seq 100); do
        bibterm status | grep -q 'still to be' || return 0
        sleep 0.1
    done
    fail "the texts are never prepared"
}

step "nothing is set up"
bibterm config set lookup=off > /dev/null
make_pdf car.pdf "Cars of tomorrow" "The automobile was rapid."
make_pdf bird.pdf "Songs of birds" "A bird sings in the morning."
bibterm add car.pdf --again > /dev/null
bibterm add bird.pdf --again > /dev/null
refused bibterm ai ask "What is fast?"
has "$out" "bibterm ai --help"
has "$(bibterm ai --help)" "config set ai_url"
has "$(bibterm ai status)" "Language model: not set up"

step "the key stays in its file"
mkdir keys
echo "my-secret" > keys/ai
fake_server my-secret > address &
helpers=$!
for i in $(seq 50); do [ -s address ] && break; sleep 0.1; done
url=$(head -1 address)
refused bibterm config set ai_key_file=/etc/key
bibterm config set ai_url="$url" ai_model=fake "ai_key_file=$HOME/keys/ai" \
    embedding_url="$url" embedding_model=fake 'embedding_key_file=~/keys/ai'
has "$(bibterm config ls)" '"ai_key_file": "~/keys/ai"'  # another machine has another home folder
has "$(bibterm ai status)" "works"
hasnt "$(bibterm ai status)" "problem"
! grep -rqa "my-secret" .local || fail "the key is in the data"

step "find by meaning, in the background"
prepared
found=$(bibterm ai search quick vehicle --limit 1)
has "$found" "The automobile was rapid."
has "$found" ", page 1"
has "$(bibterm ai search bird --in 'title:cars')" "automobile"
hasnt "$(bibterm ai search bird --in 'title:cars')" "sings"

step "ask"
answer=$(bibterm ai ask "What is fast?" 2> warnings)
has "$answer" "It is so [1]. This is made up [?]."
has "$answer" "[1] "
has "$answer" "    Cars of tomorrow The automobile was rapid."  # what the answer is based on
has "$(cat warnings)" "does not exist"
[ "$(bibterm --json ai ask "What is fast?" | grep -c '"cited": *true')" -ge 1 ] || fail "no source in the JSON answer"

step "summaries and tags are kept only when wanted"
key=$(bibterm ls title:cars --json | sed -n 's/.*"citekey": *"\([^"]*\)".*/\1/p' | head -1)
bibterm ai summary "$key" < /dev/null > /dev/null
[ "$(bibterm ls has:note | grep -c .)" = 0 ] || fail "a summary was kept without asking"
bibterm ai summary "$key" --save > /dev/null
has "$(bibterm show "$key")" "summary.md"
has "$(bibterm ls sings:x 2>&1; bibterm ls "made up")" "$key"
refused bibterm ai tags "$key"
has "$out" "list of tags"

step "the server is gone"
kill $helpers
helpers=
sleep 0.2
refused bibterm ai ask "What is fast?"
has "$out" "does not answer"
has "$(bibterm ai search bird 2>&1)" "Searched by words only"
bibterm add title="Life goes on" > /dev/null
has "$(bibterm check)" "all good"

echo "all good"
