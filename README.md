# bibterm

A bibliography and file manager. An engine keeps your items, PDFs and notes; frontends only talk to it.
Everything is built from source and needs nothing but the C library at run time.

**Status:** early. It identifies PDFs, searches their text, works on one machine, over ssh and offline, has backups, and
answers questions from your library with a local language model. See the [progress report](docs/plan-base/PROGRESS.md)
and the [design](docs/plan-base/PLAN.md). To write your own frontend, see [the protocol](docs/protocol.md).

## Install

You need Linux, a C and C++20 compiler, Make, CMake 3.24 or newer, and internet access for the first build, which
takes a few minutes.

```
cmake -B build
cmake --build build -j4
ctest --test-dir build -j8
cmake --install build --prefix ~/.local
```

Your data goes to `~/.local/share/bibterm`. `bibterm data` shows where it is, how large it is and when it was backed up.
`bibterm data move DIR` moves it: everything is copied and checked first, and the old folder stays until you remove it.
`bibterm data new DIR` starts another library, and `bibterm data use DIR` goes back to one.

`bibterm config ls` explains everything that can be set, and `bibterm config set NAME=VALUE` changes it. In `bibterm-tui`,
"Settings" and "Data and backups" are at the bottom on the left.
## Several devices, one server

Install bibterm on the server too, and choose its data folder there with `bibterm-engine init --data DIR`.
Then, on each device:

```
bibterm connect HOST
```

`HOST` is whatever works with `ssh HOST`. bibterm opens no port, runs no service and has no passwords of its
own; ssh does all of that. `bibterm connect --local` goes back to this machine.

Commands are much faster if ssh keeps one connection open. In `~/.ssh/config`:

```
Host HOST
  ControlMaster auto
  ControlPersist 10m
  ControlPath ~/.ssh/%C
```

Programs that stay connected can use a forwarded socket instead: run `bibterm-engine --listen PATH` on the
server, forward it with `ssh -N -L LOCALPATH:PATH HOST`, and use `bibterm connect --socket LOCALPATH`.

## Adding things

```
bibterm add paper.pdf --to HPC/GPU --tag read   # finds out what it is and fills in the details
bibterm add 10.1038/nature14539 arXiv:1706.03762 978-0-262-03384-8
bibterm ls is:unsure                             # where bibterm was not certain
bibterm accept ITEM 1                            # the first suggestion; or a DOI, or none
bibterm add ~/papers                           # all PDFs in this folder and below
bibterm duplicates
bibterm merge ITEM INTO                        # one item of two
```

A PDF whose work you have already goes to that item: as its main file, or as an attachment if it has one. This also works for
the arXiv version of a published paper, and if it only turns out later what a PDF is. What cannot be identified is under
"To identify" in `bibterm-tui`, or `bibterm ls is:unsure`.

Title, authors or an ID from the PDF are sent to doi.org, Crossref, DataCite and Open Library to find its record.
`bibterm config set lookup=off` turns that off. A record is only used without asking if it fits what is printed in
the PDF. For scanned pages, switch on text recognition: `bibterm config set ocr=eng+deu`.

The text of your PDFs becomes searchable shortly after adding them.

## Works that cite an item

```
bibterm citing ITEM                              # newest first; asks which ones to add
bibterm citing ITEM sparse solver --to HPC/GPU   # with these words, and without what HPC/GPU has already
bibterm references ITEM --sort=-cited            # what it cites
```

This asks openalex.org. A free key from openalex.org/settings/api-key, in the variable `OPENALEX_API_KEY`, allows more
requests a day; it is not stored.

## On the whole screen

```
bibterm-tui
```

Collections on the left, items on the right, their details below.

**`Ctrl+P` finds everything by its name.** Type a few letters: `cib` is "Cited by", `gpu tun` goes to the collection
GPU/Tuning, `zotero` takes over a Zotero library. Each line also shows the key, if there is one. Where a file or folder is
asked for, Tab completes it. The same keys work in every list:

| Key | |
|---|---|
| `j` `k`, arrows, `g` `G`, `^D` `^U` | Move |
| `l` or Enter, `h` | Go in, go back. An item without files opens its web page |
| `/` | Search |
| `Space`, `v` | Mark a line, mark all or none. From the left side, `v` marks all items of the collection |
| `a` | Add here: a DOI or file, or the works marked in this list, which also goes back to the items |
| `c`, `C` | Works that cite this item, or that it cites; the same again on any of these works, as deep as you like |
| `s` | Sort: by author, title, year, journal and more; the same again reverses |
| `f` | The files of an item, also to attach some |
| `o` `n` `e` `t` | Open the file, write a note, edit the fields, change tags |
| `p` `d` `u` | Put into a collection, remove, undo |
| `y` | Copy the citation keys |
| `^P` or `:` | All actions and collections by name, or any `bibterm` command, with `%` for the current item |
| `?`, `q` | All keys, close |

`Ctrl+P` also has **Copy titles**, **Copy DOIs** and **Copy paths of PDFs**, for all marked items or the current one. What
you copy goes to the clipboard and into a new file in `/tmp`, one per line; the line at the bottom shows its path. The PDFs
are fetched to this machine first, as `o` does it; `bibterm sync --clean` removes these copies again. For the clipboard,
GNOME's terminals need `wl-copy` (package `wl-clipboard`) or, with X11, `xclip` or `xsel`.

## Reading, annotating and notes

```
bibterm open ITEM         # opens a copy on this machine; annotate and save as usual
bibterm sync              # uploads what you changed
bibterm note ITEM         # edits a note in $EDITOR and uploads it
bibterm status            # connection, conflicts, and files that wait for sync
```

The editor is the one in `$VISUAL` or `$EDITOR`. If neither is set, `bibterm-tui` asks once which of the installed ones to
use; "Settings" can change it.

This also works offline with files you opened before. If a file was changed on two devices, both versions are
kept: `bibterm versions ITEM` shows them and `bibterm resolve ITEM` settles it.

## Backup

```
bibterm backup /mnt/usb/bibterm --keep 10        # onto this machine, also from a server
bibterm backup                                   # to the same folder again
bibterm restore /mnt/usb/bibterm --into DIR      # into a new folder; the library in use is not touched
bibterm data use DIR                             # if you want to go on with the restored one
bibterm check --repair-from /mnt/usb/bibterm     # gets damaged files back
bibterm prune                                    # lists old versions of files, and asks before removing them
bibterm export DIR                               # a readable tree with a .bib file
```

A backup has everything, including settings, types and history. Later ones only copy what is new. In `bibterm-tui`, all of
this is under "Data and backups", and the top line reminds you if the last backup is more than a week old.

`bibterm data wipe` deletes everything for good: items, files, the trash, collections, settings and the history. It first
shows what there is, and you have to type words like `delete 14 items`. Backups stay. In `bibterm-tui`, press `Ctrl+P` and
type `wipe`.

## Coming from Zotero or Papis

```
bibterm migrate zotero --dry-run         # shows what would be taken over; default folder ~/Zotero
bibterm migrate zotero
bibterm migrate papis ~/Documents/papers
```

Collections, files, notes, annotations and tags come along, and the other program's data is not changed. You can repeat
it later to get what is new.

## Questions, with a local language model

Optional. It needs a server with an OpenAI-style API, such as `llama-server`, that the engine's machine can reach.

```
bibterm config set ai_url=http://127.0.0.1:8080/v1 ai_model=NAME ai_key_file=~/.config/llama/api-key
bibterm config set embedding_url=http://127.0.0.1:8081/v1 embedding_model=NAME   # finds by meaning, not only words
bibterm ai ask "Which preconditioner works best on GPUs?" --in in:HPC
bibterm ai search "memory limits of sparse solvers"
bibterm ai summary | tags  doe2024title
```

Answers name the item and page they come from, and bibterm checks that these exist. Nothing is stored unless you
agree. For embeddings, `Qwen3-Embedding-0.6B` works well and runs on a CPU:

```
llama-server -m Qwen3-Embedding-0.6B-Q8_0.gguf --embeddings --pooling last -ub 2048 -b 2048 --port 8081
```

## Use

```
bibterm add refs.bib --to HPC/GPU --tag imported
bibterm add paper.pdf title="A title" author="Doe, Jane and Lee, Kim" date=2024 gpu-model=H100
bibterm search sparse author:doe year:2020.. -tag:read
bibterm search 'in:"My papers/GPU" (type:thesis OR has:note)'
bibterm show | set | edit | tag | attach | get | history | undo | rm  doe2024title
bibterm bib in:HPC -o refs.bib       # or --csl for CSL-JSON
bibterm text | annotations  doe2024title
bibterm type add poster name=Poster extends=presentation fields=session,board
bibterm check --repair
```

Any field name works and is searchable. `bibterm --help` and `bibterm COMMAND --help` list the rest, and
`bibterm --json ...` prints JSON for scripts.

## License

AGPL-3.0, see [LICENSE](LICENSE).
