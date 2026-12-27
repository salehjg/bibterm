# bibterm: design plan

A bibliography and file manager with a separate engine and frontends. The engine lives with your
files, usually on a server. Clients on any number of machines reach it through ssh.

Status is tracked in [PROGRESS.md](PROGRESS.md).

## 1. Goals and limits

- **The engine does all the work.** Any frontend, CLI or GUI, gets everything it needs from the same
  protocol. The CLI comes first.
- **No network server.** Nothing listens on a network port. ssh and Tailscale, which you manage,
  provide access, encryption and login.
- **One machine is the simple case.** Install both programs and run them, with no setup.
- **No silent data loss**, whatever two clients do at the same time.
- **One data folder holds everything**, at a location you choose. It can be moved or restored to
  another path or machine and still work.
- **Damage is detected and repairable**, not only avoided.
- **Builds from source.** CMake downloads and builds every library it needs.
- **Small code.** Anything that can be data is data, not a class.

**Access is ssh's job.** The engine has no users, passwords or permissions. Whoever can log in over ssh
as the account that owns the data folder can use it. Each person who installs bibterm manages that
themselves.

**Linux comes first.** macOS and Windows come later, so code that depends on the operating system stays in
a few small files.

## 2. What Papis and Zotero do

I read the current sources of both (December 2026).

| Topic | Papis | Zotero | bibterm |
|---|---|---|---|
| Source of truth | `info.yaml` in one folder per item | SQLite, plus a storage folder | SQLite, plus files stored by hash |
| Search index | Rebuildable cache | The same SQLite database | Separate, rebuildable SQLite file |
| Two writers | Rewrites the YAML in place, with no lock | One app owns the database | Transactions, compare before write |
| File conflict | Left to you; optional git support | Detected by hash, then you keep one side | Both versions kept until you decide |
| Custom types | `type` is a free text field | Tables exist, marked "shouldn't be used yet" | JSON definitions you can edit |
| Identifying a PDF | First DOI in the raw file bytes | Sends five pages of words, positions and fonts to its own service | Several clues, looked up and checked against the PDF |

Papis's method is weak because text inside a PDF is usually compressed. Zotero's is much better, but
the deciding part runs on its server, and I found no public source for it. Section 8 describes what
bibterm does instead and how it scored.

Papis is GPL and Zotero is AGPL. This design borrows ideas from them, not code.

## 3. Architecture

```
 laptop                                      server (or the same machine)
┌────────────────────┐    ssh stdin/stdout   ┌──────────────────────────────┐
│ bibterm (commands) │◄─────────────────────►│ bibterm-engine               │
│ bibterm-tui        │   or forwarded socket │  database, files, index      │
│ working copies     │                       │  import, search, AI, BibTeX  │
└────────────────────┘                       └──────────────┬───────────────┘
                                                            │ 127.0.0.1:8080
                                                      llama-server (your llm tool)
```

There are three main programs:

- `bibterm-engine` owns the data folder. It is the only program that reads or writes it, apart from the
  small `bibterm-pdf` helper it starts to read a PDF.
- `bibterm` is the CLI. It holds only a connection address and working copies of files you opened.
- `bibterm-tui` fills the whole terminal, like vim or htop. See section 13.

**Frontends stay thin, so another one needs no changes to the rest:**

| Layer | What it holds | Lines |
|---|---|---|
| Engine | All rules: search, import, citations, conflicts, BibTeX, AI, backup | about 6,900 |
| Shared client code, `src/client` | What must happen on the user's own computer: connecting, working copies, opening and editing files, reading Zotero's data | about 1,900 |
| CLI, `src/cli` | Arguments in, text out | about 1,400 |
| Full screen, `src/tui` | Keys in, lists out | about 1,650 |

Neither frontend knows the other. Both are tested against the same engine.

### How a client connects

1. **Same machine:** the client starts `bibterm-engine --stdio` as a child process.
2. **Over ssh (default for remote):** the client runs `ssh HOST bibterm-engine --stdio`. This is how
   git and rsync work. The engine exits with the client, so there is no daemon to maintain. It is also
   found in `~/.local/bin`, which is often missing from `PATH` for such commands. Settings for
   interactive use, such as port forwardings, are switched off for these connections.
3. **Forwarded socket (optional):** `bibterm-engine --listen PATH` serves a Unix socket that only
   your user can open, and starts an engine process for each client. You forward it with `ssh -L local.sock:remote.sock HOST`. This suits a GUI
   that stays connected.

All three carry the same bytes. Each connection gets its own engine process, so correctness comes
from database transactions and never from shared memory.

## 4. Storage

### The data folder

```
<data>/
  bibterm.db                   all records and their history (SQLite)
  files/ab/<sha256>           PDFs and every other file, never modified
  journal/000000000001.jsonl  second copy of every change, as plain text; named after its first change
  cache/                      search index and extracted text; safe to delete
  last-backup.json            when the last backup was made, for the reminder in bibterm status
```

**You choose where it is.** The first of these that is set wins: `--data DIR`, the `BIBTERM_DATA`
variable, the engine's own config file, then `~/.local/share/bibterm`. `bibterm-engine init --data DIR`
writes the config file, which lives outside the data folder in `~/.config/bibterm/`.

**It never stores where a file is.** A record holds a file's hash, and the engine works out
`files/ab/<sha256>` from that. The folder an imported file came from is not kept, only its name. The
data folder does not know its own location, so it can be moved or restored anywhere. The only path a
setting may hold is the AI key's, relative to your home folder (see Settings below).

The data folder must be on a local disk of the engine's machine, because SQLite's locking is
unreliable on network filesystems.

### Why a database, and how unknown fields work

An earlier draft used one JSON file per item. SQLite is the better choice: a change to several
records either happens fully or not at all, and there is no separate index to keep in step with the
truth. PDFs stay as ordinary files.

Fields do not need to be known in advance. All records share one table, and each stores its content
as JSON:

```sql
CREATE TABLE record (kind TEXT, id TEXT, citekey TEXT UNIQUE, json TEXT, sum TEXT, PRIMARY KEY (kind, id));
CREATE TABLE change (seq INTEGER PRIMARY KEY, time TEXT, device TEXT, kind TEXT, id TEXT, json TEXT, sum TEXT);
```

A new field such as `gpu-model` is just another key, with no change to the database. Every key is
searchable by name, and every value is in the text index. I tested this with 20,000 items that used
300 made-up field names, on a RAM disk:

| Search | Time |
|---|---|
| A word anywhere, in any field | 1 ms |
| Part of a value in one made-up field | 42 ms |
| An exact value in any field | 44 ms |

The citation key has its own column, so it is unique and found directly.

**One sequence keeps the copies in step.** Each edit writes the record and a `change` row in the same
transaction. The journal and the search index both follow `change.seq`. If the engine dies before
they catch up, the next start continues from the last number they saw. The `change` table is also
the edit history, so metadata edits can be undone.

**Why names are safe.** Titles and original filenames never become paths. Records have random
lowercase IDs, and files are named by SHA-256. When you want a readable tree, `bibterm export DIR`
writes one with cleaned names.

### Protection against damage and loss

| Threat | Protection |
|---|---|
| The engine or ssh is killed during a write | SQLite transactions. In a prototype I killed 30 writers; none of about 278,000 confirmed writes was lost |
| Power loss | Full flushing on commit. A file is flushed before any record refers to it |
| A record is silently damaged | A checksum per record finds it; the journal repairs it |
| The database is destroyed or lost | The engine refuses to start an empty one; `bibterm-engine rebuild` restores it from the journal |
| The journal is damaged or lost | It is written again from the database |
| A PDF is silently damaged | Its content no longer matches its name; `check --repair-from BACKUP` restores it |
| The search index is damaged | It is rebuilt |
| Something is deleted by mistake | Trash and history; file contents stay until `prune` |
| The disk is full | The write fails and is rolled back |
| The disk or server is lost | Only a backup elsewhere helps, so `bibterm status` warns when the last one is old |

The record checksum matters. I changed single bytes inside records 40 times: SQLite's own integrity
check noticed none of them, and the checksum noticed all 40.

The journal protects against a damaged database, not a dead disk, because both are on the same one.

### An item

```json
{
  "id": "k7m2qx9d4hwt1c8r",
  "rev": 5,
  "library": "main",
  "type": "journal-article",
  "citekey": "waskom2021seaborn",
  "fields": {
    "title": "seaborn: statistical data visualization",
    "author": ["Waskom, Michael"],
    "date": "2021-04-06",
    "journal": "Journal of Open Source Software",
    "doi": "10.21105/joss.03021",
    "gpu-model": "any field you like"
  },
  "tags": ["plotting"],
  "collections": ["c3n8v5z0a2kd7f1m"],
  "files": [
    {
      "id": "p4x8", "name": "paper.pdf", "role": "main",
      "versions": [
        {"id": "a81f", "hash": "9f2c…", "size": 482113, "parents": [], "device": "laptop", "time": "2026-12-24T16:00:00Z"}
      ]
    }
  ]
}
```

- Field names follow BibTeX, so export is almost direct and `bibterm set` uses names you know.
- **A note is a file with the role `note`** containing Markdown. Notes therefore get versions,
  conflict handling and offline editing without extra code.
- An item can be in several collections. Collections nest through `parent`. Deleting a collection
  never deletes items.

### An item type

```json
{
  "id": "workshop-paper",
  "name": "Workshop paper",
  "extends": "conference-paper",
  "fields": ["workshop"]
}
```

Types inherit everything through `extends`: suggested fields, and `bibtex`, the entry type for export.
`aliases` lists further entry types that import recognizes. An entry type that no item type knows is
kept in the field `entrytype`, so export gives it back. A type suggests fields; it does not forbid others. The
initial set is journal article, conference paper, workshop paper, preprint, book, book chapter,
thesis, report, presentation, source code, dataset, web page and other. They are records like any
other, so you can edit them and backups include them. A type in use cannot be deleted.

### Settings

Every preference is a record in the database, so it is backed up and shared by all clients. Three
things stay outside the data folder because they belong to one machine: the data folder's location,
each client's connection address, and the AI key.

The engine describes each setting: what it means, which kind of value it takes, and its default. So every frontend shows
the same, and a new setting needs no change in them.

Settings cannot contain absolute paths. The AI key is given as a path under `~/` on the engine's machine, and
external commands by name. If one is missing on a new machine, only that feature is off and the engine says why.

## 5. Simultaneous clients and conflicts

### Records

Every write is one database transaction. A crash leaves either the old record or the new one, and
other clients wait a moment for their turn.

An edit names each field it changes, with the value the client last saw:

```json
{"path": "/fields/title", "old": "Seaborn", "new": "seaborn: statistical data visualization"}
```

The engine applies the edit only if every `old` value still matches. Edits to different fields both
succeed. Edits to the same field return a conflict that shows both values. Tags and collections are
added or removed one at a time, so two clients can tag the same item.

### Files and notes

Contents are never overwritten. Each upload adds a version that names its parent:

```
A ──► B (laptop)
 └──► C (desktop)      two current versions: the item is flagged
```

You then choose one of these:

- **Merge:** upload a merged file whose parents are B and C. For text, the engine merges changes to
  different lines itself. Where both changed the same lines, you decide in your editor.
- **Pick one:** its content becomes a new current version, and the other stays in the history.
- **Keep both:** the second becomes a separate file on the same item.

PDF annotations cannot be merged automatically. For PDFs the choices are to pick one, keep both, or
merge by hand.

Old versions are removed only by `bibterm prune`, which lists what it will delete first. It never
removes contents uploaded within the last day, so it cannot break an upload in progress.

### Editing on your own machine

1. `bibterm open ITEM` downloads the file into a working folder and opens it in your viewer.
2. You read, annotate and save as usual.
3. `bibterm sync` uploads files whose hash changed, as new versions based on the one you opened.

`bibterm note ITEM` does all three steps around your editor. Without a connection, changed files wait
in the working folder and `bibterm status` lists them. A changed working copy is never deleted or
replaced. If a connection drops after an upload, retrying does not create a duplicate, because the ID of a
version follows from its content and its parents.

Offline, `open` and `note` use the copy from last time. Without a file name they choose the same file as
they would online, or refuse if that is not known.

Working copies are tied to the library's ID, not to a server name or path. After you restore onto
another server, waiting edits still reach the right library. If the restored backup is older than the
version you edited, your upload is kept as a separate version and flagged.

### Walkthrough

| Situation | Result |
|---|---|
| Two clients edit different fields | Both edits are saved |
| Two clients edit the same field | The second gets a conflict showing both values |
| Two devices edit the same note | Two versions, item flagged, three-way merge offered |
| A PDF is annotated offline while the server copy changes | Two versions, item flagged |
| The engine is killed during a write | The old or new record survives; journal and index catch up at the next start |
| ssh drops during an upload | The partial upload is discarded and the working copy stays queued |

## 6. Protocol: everything a frontend needs

Messages use JSON-RPC 2.0. Each frame has a one-byte kind (JSON or binary) and a four-byte length.
File contents travel as binary frames after the JSON message that announces their size, so large
files are streamed and not loaded into memory.

The engine first sends a short marker, and the client skips anything before it. Text printed by a
remote shell's startup files therefore cannot corrupt the stream. A `hello` call then checks the
protocol version, lists the methods of this engine and the ID of its data, and gives the device name used in the history. If the
data folder cannot be opened, the client gets the reason as the answer.

**Rule: a frontend only displays things and passes on what the user does.** Search, import, conflict
rules, BibTeX and AI all live in the engine. The CLI uses only this public protocol, so whatever it
can do, a GUI can do too.

| A frontend needs | Methods |
|---|---|
| Read and edit any record, with history and undo | `record.get`, `.list`, `.create`, `.edit`, `.remove`, `.history`, `.undo` |
| Fast lists: pages, sorting and totals | `item.search` |
| Works that cite an item or that it cites, without those that are here already | `item.citations` |
| Counts and completion: tags, types, years, libraries, collections, fields | `item.count` |
| Forms for any item type; the tree of collections; collections by path | `type.get`, `collection.tree`, `collection.find` |
| Live updates when another client changes something | `changes.wait` |
| Files, whole or in part, and their versions | `blob.put`, `blob.get`, `file.add`, `file.edit`, `file.commit` |
| Settling a conflict | `file.pick`, `file.keep-both`, `file.merge` |
| Previews and a reader: page images, text with positions, outline, whole text | `page.image`, `page.text`, `file.outline`, `file.text` |
| Highlights and comments stored in a PDF | `file.annotations` |
| Import with suggestions to accept or reject, and duplicates | `item.import`, `item.lookup`, `item.accept`, `item.duplicates` |
| BibTeX in and out, CSL-JSON out | `bibtex.import`, `bibtex.export`, `csl.export` |
| AI search, questions, summaries and tags, with streamed answers | `ai.search`, `ai.ask`, `ai.summary`, `ai.tags`, `ai.status` |
| What still waits to be read or looked up | `work.status` |
| Settings in words; the data folder: where it is, a new one, another one | `setting.list`, `data.info`, `data.create`, `data.use`, `data.move` |
| Deleting everything, in two steps | `data.wipe` |
| Maintenance | `snapshot.get`, `snapshot.restore`, `blob.missing`, `backup.check`, `backup.done`, `backup.status`, `check`, `reindex`, `prune` |

- **Live updates** use the change sequence from section 4. A client asks for changes after the last
  number it saw, and the call waits until there are some. Another request ends the wait early.
- **Long work does not block.** After answering, the engine starts `bibterm-engine work` if something waits:
  documents to read for searching, or lookups to repeat. That process works alone, with low priority, and
  ends when it is done. What waits follows from the data itself, so nothing is lost if it is stopped. It can
  also be run from cron.
- **A GUI need not be C++.** The working copies and upload queue are a small client library for C++
  frontends. Others can use the protocol directly. [protocol.md](../protocol.md) describes every method, with a
  complete small client in Python.
- **A frontend with a mistake cannot damage the data.** The engine checks what it is given and answers with an error.

Citations in thousands of journal styles need a separate style processor. That is left for later;
BibTeX and CSL-JSON cover LaTeX, Typst and Pandoc.

## 7. Search

Words are combined with AND. `OR`, parentheses and `-` for "not" are supported.

```
sparse "matrix multiplication" author:davis year:2015..2022 -tag:read
(type:thesis OR type:book) in:HPC/GPU has:note
is:conflict
```

- **Text:** plain words search titles, authors, fields, notes and the text of PDFs. `title:`,
  `author:`, `note:` and `text:` limit the search.
- **Filters:** `tag:`, `type:`, `lib:`, `year:`, `added:`, `modified:`, `has:`, `is:` and any field
  name. `in:` includes subcollections.
- **Saved searches:** use one as `@name` inside any query.
- **Trash:** items in the trash are left out unless the query says `is:trashed`.

A small parser turns this into SQL with bound values. SQLite's FTS5 handles the text part. Section 9
adds search by meaning.

## 8. Import and metadata

### How a PDF is identified

1. **Read the PDF.** `bibterm-pdf` returns the text of each page with positions and font sizes, plus the
   file's metadata and links. It is a separate process with time and memory limits, so a damaged PDF
   cannot take the engine down.
2. **Collect clues.** arXiv ID, DOIs in the metadata, text and links, and ISBNs. An ISBN counts only if
   it is labelled "ISBN" and its check digit is right.
3. **Look up each ID** at doi.org, or Open Library for ISBNs. arXiv papers are looked up at DataCite, which has the
   same records and is much faster. If one of the two does not answer, the other is asked.
4. **If no ID passes, search by title** in Crossref and DataCite. The title is taken from the largest
   text on the first pages, ignoring rotated text such as arXiv's side stamp. Up to three candidates are
   tried, because the largest text can be the name of the journal.
5. **If that fails, ask the local LLM** to read the title and authors from page 1, and search again.

**Every result is checked against the PDF before it is applied:**

- An ID printed in the file is accepted if the record's title appears there prominently, or nearly matches
  and the authors match too.
- The exact title in small print is a citation. It is not accepted, even if the authors match, because many
  cite their own work.
- A search result is accepted only if the title matches exactly and at least half the authors appear.
- If two papers of the same journal share the first page, bibterm asks.
- A document of 50 pages or more is never taken for a chapter. Edited books print the titles and DOIs of
  their chapters near the front.
- Everything else becomes a list of suggestions, without those that have nothing in common with the
  document. LLM output never skips these checks.

### How well it works

I tested this on random open-access PDFs from OpenAlex with known DOIs, in many languages, published from
1883 to 2026. The rules were developed on the first set. The other two were fetched afterwards.

| Set | Identified | Asks | Wrong |
|---|---|---|---|
| 245 papers, used to develop the rules | 199 (81%) | 46 | 0 |
| 96 fresh papers | 70 (73%) | 26 | 0 |
| 45 fresh books | 33 (73%) | 12 | 0 |
| **All 386** | **302 (78%)** | **84** | **0** |

- 37 of the 302 were found under another DOI of the same work, such as a preprint or a repeat deposit.
- The books exposed one mistake, a book taken for its own first chapter. The rule for that was added
  afterwards, so the 0 in that row was not measured on unseen files.
- When bibterm asks, the right record is among the suggestions in 32 of the 84 cases. In the others, most
  works are known to these services only under a title in another language, or not at all.
- Papis's method, the first DOI in the raw bytes, identified 4 of the 247 PDFs of an earlier comparison. The
  first DOI in the extracted text identified 123.
- **Scans:** 23 papers were turned into pictures and imported with text recognition. 17 were identified, 4
  asked, 2 waited for a service, none was wrong.
- **ISBNs:** 8 of 8 books typed in by ISBN were found.
- **Perfect automatic results are not possible**, because about half of such files do not contain their own
  DOI anywhere. The goal is therefore: never apply a wrong record silently, and ask quickly when unsure.

**Nobody waits long.** A request that takes 20 seconds is given up and not repeated, and after 30 seconds no more are
made. If a service does not answer, the item is added anyway and looked up again in the background, at most once an
hour. The test program is part of the project (`lookup_test`), so a change that lowers the score is noticed.
You can also run it on your own library.

### Other imports

`bibterm add` also accepts a DOI, arXiv ID, ISBN, `.bib` file, or a folder, of which it adds all PDFs.

**Files find their item.** If the work is already there, no second item is made. A PDF becomes its main file, or an
attachment if it has one; the same content is never added twice. The work is recognized by its DOI, arXiv ID, ISBN, or title
and year. The PDF of a preprint also belongs to the published work with the same title and first author, although that has
another DOI. If it only turns out later what a PDF is, by the user or in the background, its item is merged into the one
that was there.

**Merging loses nothing.** The item that stays gets the files, tags and collections, and the fields that it lacks. The other
one goes into the trash as it was, and `undo` brings it back. Who still has one of its files open uploads to the item that
stays. `bibterm merge` does the same by hand.

**A large folder** is added file by file. If the services do not answer three times in a row, the rest is added at once and
identified in the background.

`bibterm duplicates` lists items that seem to be the same work. `bibterm config set lookup=off` turns off
online lookup. What you type yourself always wins over what is found.

BibTeX is generated from the record. Citation keys are created as author, year and title word, and
are kept unique.

### If Python is ever needed

Nothing in this plan needs it. The likely reason to add it later is a publisher-specific scraper. The
rules would be:

- **Python is never embedded in the engine.** That would tie the engine to one Python version and to
  whatever environment is active.
- **It is an optional helper program.** The engine sends it JSON and reads CSL-JSON back. Any language
  works, including Zotero's translation server. If the helper fails, only that lookup is skipped.
- **Each helper gets its own venv**, in `~/.local/share/bibterm-helpers/`, outside the data folder. The
  list of packages is a setting, so the venv can be recreated on a new machine.
- **It is started by the full path of the venv's Python, with `-I`.** Nothing is ever activated.

Clashes are real with a careless setup, and these rules avoid them:

| Situation | Careless setup | With these rules |
|---|---|---|
| Another venv is active | `python3` runs the other venv's Python (tested) | The full path still runs ours (tested) |
| conda is active | `python3` is conda's, for the same reason | As above |
| `PYTHONPATH` is set | A foreign module replaced a standard one (tested) | `-I` ignores it (tested) |
| The venv is moved or restored elsewhere | Its scripts stop working, because it stores absolute paths (tested) | It is outside the data folder and is recreated |
| The system Python is upgraded | Packages disappear, because they sit under `lib/python3.14` | The engine sees the version change and recreates the venv |
| Installing into the system Python | Refused on Arch (tested) | Never done |

## 9. PDF text and AI

### Text quality

The same extracted text feeds the lookup, keyword search and AI, so it is stored once, page by page.
I compared four PDF engines on 154 PDFs:

| Engine | Title found | Mean share of the abstract intact | Could not read |
|---|---|---|---|
| MuPDF | 140 | 85% | 1 |
| PDFium | 140 | 84% | 1 |
| Poppler | 135 | 85% | 1 |
| Xpdf | 136 | 86% | 5 |

Text quality is about equal, so other needs decide. **bibterm uses MuPDF.** It also gives font sizes,
positions, page images and annotations, which the lookup and a GUI need, and it builds from source.
Xpdf, my earlier choice, refuses PDFs marked "no copying", and its text tool offers none of those
extras. PDFium has a freer license but needs Google's own build tools.

Before indexing, the engine rejoins hyphenated words, removes repeated headers and footers, and
separates the reference list, so that cited titles do not count as content. It flags files with
little or garbled text.

**Scans** go through text recognition if you switch it on with the languages you need, such as
`bibterm config set ocr=eng+deu`. MuPDF's source includes Tesseract, so this needs no Python. The data of a
language, a few MB, is fetched once and kept in the cache folder. A page takes about 3 seconds with one
language and longer with two, so a scanned book is read in the background.

### Search by meaning

Text is cut into passages of about 150 words, each with its item and page number. An embedding model
turns each passage into a vector. A search combines keyword ranking and vector similarity.

I tested this with 83 sentences from English abstracts, against passages from the papers' later pages,
using a small embedding model:

| Right paper in first place | Full sentence | Five words |
|---|---|---|
| Keywords, all required | 6% | 6% |
| Keywords, ranked | 75% | 48% |
| Meaning only | 88% | 41% |
| Both combined | 82% | 49% |

Combining both is the safest default, because neither one wins for every kind of query. The two rankings are
combined by position, because their numbers cannot be compared.

The finished program was tested with 96 real papers in many languages. A language model wrote 43 questions about
random passages, in other words than the passage uses:

| Among the 12 passages found | Right paper | Exact page |
|---|---|---|
| Words only | 86% | 72% |
| Words and meaning, `nomic-embed-text-v1.5` (English, 0.15 GB) | 95% | 77% |
| Words and meaning, `Qwen3-Embedding-0.6B` (many languages, 0.6 GB) | 100% | 91% |

So the second model is the better choice for a library in several languages. On a CPU a search takes half a second
with it, and a tenth with the first.

Vectors live in the cache folder, with one byte for each number. Comparing a query with 200,000 passages, roughly
5,000 papers, takes 0.1 to 0.5 seconds with a plain loop, so no vector database is needed. Without an embedding
model, or while its server is off, the words alone are used and the user is told.

### Asking questions

`bibterm ai ask "..."` finds the 12 best passages in the library, or in what a search such as `--in in:HPC` or
`--in key:smith2020` finds, and gives them to the LLM. The answer names its passages as `[2]`. **The engine checks
every one of these numbers**: one that does not exist becomes `[?]`, and an answer without any source comes with a
warning. Below the answer are the item, page and beginning of each passage it used, so you can check it.

`bibterm ai summary ITEM` summarizes a document with page numbers that are checked in the same way.
`bibterm ai tags ITEM` suggests tags and prefers those you already use. Both ask before they store anything.

`bibterm lookup ITEM` asks the model for the title if the usual rules cannot identify a document. The model's word
is not trusted: the title must be printed on the first pages, and the search result must pass the same rules as
always (section 8). This helps rarely: of 84 papers that the rules could not identify, it solved one, and got none
wrong. The others are simply not registered under the title they print.

The instructions for the model are settings you can replace: `prompt_ask`, `prompt_summary`, `prompt_tags` and
`prompt_title`. Text from a document can contain instructions of its own, but a model's answer is only ever shown or
offered, so it cannot change anything.

### Your llm tool

The engine calls any OpenAI-style API. Your `llm` tool already provides one at
`http://127.0.0.1:8080/v1`, with its key in `~/.config/llama/api-key`:

```
bibterm config set ai_url=http://127.0.0.1:8080/v1 ai_model=qwen3.6-35b-a3b ai_key_file=~/.config/llama/api-key
bibterm config set embedding_url=http://127.0.0.1:8081/v1 embedding_model=NAME
bibterm ai status
```

The setting stores the location of the key, never the key. `ai_options` holds what only your server understands,
such as `{"chat_template_kwargs":{"enable_thinking":false}}`, which makes Qwen models answer at once.

- With the engine on the same server, it calls that address directly and no tunnel is needed.
- With the engine on a laptop, `llm tunnel` provides the same address. The laptop also needs a copy
  of the key file.
- **Your server keeps one model loaded at a time** (`--models-max 1`). Search needs an embedding model
  and answers need a chat model, so they would keep replacing each other. The embedding address is
  therefore a separate setting. A small embedding model can run on the CPU as a second server.
- Some embedding models expect a word before each text, such as `search_query: `. That is what
  `embedding_query_prefix` and `embedding_text_prefix` are for.
- Embedding a library takes a while: a CPU manages about 5 to 10 passages per second, and a paper has 50 to 100. It
  runs in the background and can be interrupted. Without an AI server, everything else still works.

## 10. Backup and restore

`bibterm backup DIR` writes to the machine you run it on, so a laptop can back up the server:

```
DIR/snapshots/2026-12-24T160000Z/bibterm.db        clean copy of the database at one moment
DIR/snapshots/2026-12-24T160000Z/manifest.json    checksums, file list, counts, format version
DIR/files/ab/<sha256>                             file contents, shared by all snapshots
```

**It covers everything in the data folder:** items, notes, all file versions, libraries, collections,
types, saved searches, settings, prompts and history. The journal and cache are left out because they
are rebuilt from the database. The machine-specific items in section 4 are not included.

- **It must be outside the data folder.** The engine follows symbolic links and refuses a target
  inside the data folder, or one that contains it. The client puts an empty file into the target; if the engine can
  see it, both are on the same machine. A folder that has other files in it is refused too.
- **It is safe while clients are writing.** SQLite produces a consistent copy of all records at one moment.
- **It does not spread damage.** Records and files are checked while they are copied. Damage is reported, and a
  damaged file never replaces a good copy in the backup. Then no older snapshot is removed either.
- **A partial backup never looks complete.** The snapshot gets its final name last, after everything has reached
  the disk. The next backup uses the files an interrupted one has already copied.
- **Later backups are small**, because only new files are copied. `--keep N` removes old snapshots, and the files
  that only they needed. `--verify` also reads the files that are already in the backup.

`bibterm restore DIR` accepts only a data folder that has no items, collections or types of its own, so it cannot
overwrite a library. Files are uploaded first. Then the records are put in place in one transaction, so an interrupted
restore leaves an empty library and can simply be repeated.

`bibterm check` runs the same checks on a data folder in use. `bibterm check --repair-from DIR` gets damaged or
missing files back from a backup.

`bibterm status` says how old the last backup is, and that there is none.

### Cleaning up

`bibterm prune` lists the old versions of files, and contents that nothing refers to, such as those of removed files.
It removes them only after you agree. Files with a conflict keep all versions, because settling it needs them.
Contents of the last day always stay, because an upload may not be recorded yet. After that, an undo that needs a
removed content is refused with the reason.

`bibterm export DIR` writes a tree that other programs can read: a folder for each item, named by its citation key,
and all items as one `.bib` and one `.json` file.

**Deleting everything** (`bibterm data wipe`) removes all records with their history, the journal, all files, and what
was made from them. It cannot be undone, so it takes two steps: the engine says what there is, and deletes it only if it
gets the matching words back, such as `delete 14 items`. They have the number of items in them, so they are no use
for another library, or if something was added in the meantime.

- **It has either happened or not.** The database is emptied in one step. What is left on the disk after an
  interruption is removed when the library is opened the next time.
- **The data gets a new identity.** Whoever has it open is told to connect again, and neither copies of files nor
  backups of the old library are taken for the new one. `backup --keep` counts only snapshots of the same library.
- **Backups stay**, and also the folder that was left behind by an earlier move.

### Moving from server1 to server2

```
laptop$   bibterm connect server1 && bibterm backup /mnt/usb/bibterm
server2$  bibterm-engine init --data /any/other/path
laptop$   bibterm connect server2 && bibterm restore /mnt/usb/bibterm
```

The path, user name and distribution can all differ. Put the AI key in place on server2 if you use
that feature. After switching, stop using server1: edits made on both would not be combined.

Do not copy the data folder with `cp` or `rsync` while the engine is running. If nothing is running, a
plain copy works.

### Coming from Zotero or Papis

`bibterm migrate zotero` and `bibterm migrate papis DIR` take over a whole library. The client reads it, because it is
on your own computer, and sends it to the engine like everything else. The other program's data is never changed;
Zotero's database is copied first, so Zotero may be running.

- **Everything comes along:** items with all their fields, creators and tags, collections with their nesting, files,
  notes, related items, the time an item was added, and what is in the trash. Each Zotero group becomes a library.
- **Unknown item types are created**, such as `patent` or `podcast`, instead of becoming `other`.
- **Zotero keeps annotations and notes in its database.** Notes become Markdown files, and the annotations of a PDF
  become a note with page numbers.
- **It can be repeated.** An item gets the same ID each time, so an interrupted run goes on where it stopped, and a
  later one takes only what is new. Items that are here already are not touched.
- **What cannot be taken over is listed:** missing files, saved searches, pictures inside notes, renamed collections,
  and citation keys that were already used.

`--dry-run` only shows what would happen.

### Moving the data folder, and restoring beside it

**A restore never replaces anything.** It goes into a new folder, is checked there, and only then may the user go on with
it. The library in use is not touched.

**Moving** copies everything into a hidden folder beside the new place, while everybody goes on working. The copy is
checked by reading all of it again. Then others wait for a moment: the last changes are added, the copy gets its name, and
a file in the old folder says where the data is now.

- **Nobody can go on in the old folder by mistake.** An engine that still has it open refuses to write there, and clients
  that connect again get to the new one. The old folder leads there, until the user removes it.
- **Whenever it is interrupted, exactly one of the two folders is in use.** What an interrupted move leaves is removed in
  the background.
- **Texts that were read or recognized, and vectors, move along**, so that nothing has to be computed again.

## 11. Code structure and build

### Dependencies

C++20 and CMake. Every library is downloaded at a fixed version, checked against a fixed SHA-256 and
built with bibterm. Installed system libraries are ignored, so every machine builds the same thing.

| Library | Used for | License |
|---|---|---|
| SQLite 3.55 | Database and text search | Public domain |
| nlohmann-json 3.12 | JSON | MIT |
| CLI11 2.7 | Command line | BSD |
| cpp-httplib 0.72 | Web requests | MIT |
| Mbed TLS 3.6 | HTTPS and SHA-256 | Apache 2.0 or GPL |
| MuPDF 1.28 | PDF text, page images, annotations, text recognition | AGPL |
| fkYAML 0.4 | Reading Papis libraries, in the CLI only | MIT |
| FTXUI 6.1 | Drawing `bibterm-tui` | MIT |
| doctest 2.5 | Tests only | MIT |

The engine is 7 MB and `bibterm-pdf` 20 MB, and both need only the C library. Most of the second is MuPDF with
text recognition, which takes about 3 minutes to build on this laptop. No build step needs Python; a build with
a `python3` that always fails works too.

MuPDF is licensed under the AGPL, so bibterm uses AGPL-3.0 as well.

**What a machine still needs:**

- To build: a C and C++ compiler, CMake, Make, and internet access the first time. A source bundle
  with all downloads included covers offline builds.
- To run: only the C library, plus `ssh` for remote use. HTTPS certificates come from the system when
  present, and otherwise from a copy included in bibterm.

A program built on a new distribution may not start on an older one, because of the C library. Build
it on each machine, or on the oldest one. Fixed versions also mean that security updates to these
libraries need a new bibterm release.

### Classes

```
src/core/     Database, FileStore, Journal, SearchIndex, Query, Documents, BibTeX, CSL, small utilities
src/engine/   Engine, Lookup, AI client, request handlers, main
src/pdf/      bibterm-pdf, the helper around MuPDF
src/rpc/      Channel (frames and messages), shared by both programs
src/client/   client library: Client, Workspace (working copies), Backup, and taking over other libraries
src/cli/      the CLI, a thin layer over the client library
src/tui/      the full-screen frontend, another one
tests/        unit tests and end-to-end tests
```

| Class | Responsibility |
|---|---|
| `Database` | Records, history, checksums and transactions |
| `FileStore` | Write, read and verify file contents by hash |
| `Journal`, `SearchIndex` | Follow the change sequence; both can be rebuilt |
| `Engine` | The operations and rules: types, collections, versions, conflicts |
| `Documents` | Runs `bibterm-pdf` and keeps the text of each file |
| `Lookup` | Asks the web services and checks a found record against the document; the only place that accepts one |
| `Channel` | Frames over a pair of file descriptors |
| `Server`, `Client` | Method dispatch on one side, typed calls on the other |
| `Workspace` | Working copies and the upload queue |

| `OpenAlex` | Citations, and bringing its records into the usual form |
| `App`, `List` | The full-screen frontend: one table of keys, and what all lists have in common |

Inheritance is used in one place: every list of the full-screen frontend derives from `List`. Item types are data, the web services differ only in one function each, and
pipes, ssh and sockets are all file descriptors, so one `Channel` class covers them.

## 12. CLI

```
bibterm connect HOST | --local | --socket PATH    --data DIR
bibterm add FILE|FOLDER|DOI|ARXIV|ISBN|BIB  --type --to COLLECTION --tag --again
bibterm lookup ITEM                     look it up again
bibterm accept ITEM                     NUMBER | DOI | none
bibterm duplicates
bibterm merge ITEM INTO
bibterm citing | references ITEM WORDS   --to COLLECTION --sort --limit --all
bibterm text | annotations ITEM
bibterm search QUERY                    --sort --json
bibterm show | set | edit | tag | rm ITEM
bibterm attach | detach | rename | get | open | note ITEM
bibterm count tag|type|year|field...    QUERY
bibterm sync | status                   --clean
bibterm versions | resolve ITEM FILE    --pick ID | --keep-both | --merge PATH
bibterm lib | coll | type | saved | config   ls, add, edit, rm
bibterm data                            use DIR | new DIR | move DIR | wipe
bibterm bib QUERY -o refs.bib           --csl
bibterm ai search | ask QUESTION        --in QUERY
bibterm ai summary | tags ITEM          --save
bibterm ai status
bibterm undo | history ITEM
bibterm backup DIR                      --keep N --verify --list
bibterm restore DIR                     --snapshot NAME --into NEWDIR
bibterm check                           --repair | --repair-from BACKUP
bibterm prune | reindex                 --yes
bibterm export DIR QUERY
bibterm migrate zotero | papis DIR      --dry-run --library NAME

bibterm watch

bibterm-engine init --data DIR
bibterm-engine rebuild
bibterm-engine work
bibterm-engine --listen PATH
```

`ITEM` is a citation key or the start of an ID. `--json` gives output for scripts.

### Citations

`bibterm citing ITEM` lists the works that cite an item, newest first, and `bibterm references ITEM` those that it cites.
They come from openalex.org.

- **What is here already is left out:** with `--to COLLECTION`, what this collection or one below it has. A work that
  is only elsewhere in the library is shown with its citation key, and adding it does not create a second item.
- **The same work is recognized** by its DOI, by the arXiv ID of its preprint, by title and year, or by title and
  web address.
- **Adding takes the full record from doi.org**, and the abstract from OpenAlex. Works without a DOI use OpenAlex's
  record.
- **An item is found there** by DOI, arXiv ID or PubMed ID, or else by title, if the year fits and the first author is
  among those listed there.
- **The key** is read from `OPENALEX_API_KEY` on the user's own computer, sent along with each request, and never
  stored. A free one covers about 10,000 pages of 100 works a day. Without one it works, too, but for fewer requests.

## 13. Full-screen frontend

`bibterm-tui` shows the collections on the left, and on the right a list with the details of the current line below it.

**The same keys work everywhere.** One table in `keys.cpp` says what can be done and with which key; the help, the command
palette and the line at the bottom are made from it. Moving, searching with `/` and marking with `Space` are written once, in `List`. Each place is such a
list and adds only what is special about it:

| List | What its own keys do |
|---|---|
| Collections, saved searches, trash | Add, rename, remove a collection |
| Settings | Change, back to the default |
| Data and backups: folder, size, last backup | What the line with → says |
| Items | Open, files, note, edit, tags, add, put into, remove, undo, citations, identify |
| Files of an item | Open, edit a note, attach, remove |
| Works that cite an item, or that it cites | Add the marked ones here, open the web page |
| Choosing a collection or an order; suggestions; the help | Take the current line |

- **Every item looks the same everywhere:** title, year, authors and type, in this order and in columns, each in its own
  colour, the title bold and the authors italic. The commands print them in the same order and colours. A terminal
  cannot change the size of letters.
- **Citations go as deep as one likes.** `c` or `C` on any work lists the works that cite it, or that it cites, even if
  it is not in the library. `h` goes back one level, to the same line and with the marks. `a` adds what is marked in
  the present list and goes back to the items.
- **Every list can be sorted.** `s` shows all the ways, and the same one again reverses it. Accents and capitals make no
  difference, and entries without the value come last. OpenAlex cannot sort by author or journal, so the engine does
  it with the 1,000 newest works and says so if there are more.
- **`v` marks everything in the list**, also what is not loaded yet, and from the left side all items of the collection.
  Only lists of citing works mark what is loaded, because each hundred is a request to OpenAlex. Marks are forgotten when
  another collection is shown, so nothing is changed that is not on the screen.
- **Copying:** citation keys, titles, DOIs and paths of PDFs, in the order of the list. The text goes to the clipboard, by
  the sequence OSC 52 and, on a desktop, by `wl-copy`, `xclip` or `xsel`, and into a new file `/tmp/bibterm-NUMBER.txt` that
  only the user can read. A path is that of the copy on this machine, because the engine may be elsewhere and its own files
  must not be changed. More than 100 MB are fetched only if the user agrees.
- **An item without files opens its web page**, by DOI, arXiv ID or address. `f` always shows its files, to attach some.
- **It never waits for the engine.** Requests run beside it, and a newer search replaces one that has not started.
  What asks services on the internet has a connection of its own, and the top line shows it until it is done.
- **It follows changes by others.** A second connection reports them, and the cursor stays on its line.
- **Everything has a name, and `Ctrl+P` finds it.** The command palette shows all actions, with their keys, and all
  collections. A word fits by its beginning, or by letters that begin words, so that few things fit by chance. What was
  used last comes first; what is impossible right now comes last, with the reason. What fits nothing runs as a
  `bibterm` command, with `%` for the current item. `:` opens the same.
- **One table says everything about an action:** its key, name, other words for it, and help. Rare actions have a name but
  no key.

## 14. Installation

```
cmake -B build && cmake --build build && cmake --install build --prefix ~/.local
```

- **One machine:** install both programs and run `bibterm add paper.pdf`. The data folder is created on
  first use. To choose its location, run `bibterm-engine init --data DIR` first.
- **Server and laptops:** install the engine on the server, choose its data folder with `init`, and
  install the CLI on each laptop. Then run `bibterm connect HOST` once per laptop. Each command
  opens a new ssh connection, so turning on `ControlMaster` in your ssh config makes them faster: 28 ms
  instead of 161 ms on a local test server.

## 15. Milestones

Each one ends in something usable, and its check must pass before the next begins.

| | Milestone | Check |
|---|---|---|
| M1 | Build and local core: database, files, journal, types, collections, search, BibTeX, CLI | Builds on a clean system with only a compiler and CMake; many processes write at once; the engine is killed mid-write; damaged records are found and repaired |
| M2 | Remote use over ssh and the forwarded socket | The same tests through a real ssh connection |
| M3 | Versions, conflicts, notes, working copies, offline queue | Every row of the walkthrough in section 5 |
| M4 | PDF reading and metadata lookup | The 247-PDF test or better: no wrong record applied, at least 75% identified; books with ISBNs and scanned files added |
| M5 | Backup, restore, check, prune | Restore under another path and user, compare every record and hash, and confirm the old path appears nowhere; damage files and repair them |
| M6 | Search by meaning, questions, summaries, tags | The search test above; a fake API for errors and timeouts, then your real server; answers cite real pages |
| M7 | Migration from Zotero and Papis | Item, collection, note and file counts match the source |
| M8 | Full-screen frontend in the terminal; works that cite an item | The same keys work in every list; marked works are added, and none twice; both frontends share the code for opening and editing |

## 16. Your requirements and where they are covered

| Requirement | Section |
|---|---|
| Separate backend and frontend, protocol that can be forwarded over ssh | 3, 6 |
| Backend has everything any CLI or GUI needs | 6 |
| Reliable DOI and ISBN detection | 8 |
| AI search over the text | 9 |
| Access managed only through ssh | 1, 3 |
| No server; many devices; simple on one machine | 1, 3, 14 |
| Libraries, collections, nested subcollections | 4 |
| Several files and notes per item | 4 |
| Item types you can add to | 4 |
| Types, preferences and settings included in backups | 4, 10 |
| Data folder location you can set; no absolute paths | 4 |
| Backup outside the data folder; restore on another server and path | 10 |
| Protection against corruption and loss | 4, 10 |
| Database for details, files on disk, unknown fields searchable | 4, 7 |
| Minimal dependencies, all built from source | 11 |
| Python and venv clashes | 8 |
| Advanced search | 7 |
| Works that cite an item, to pick from | 12 |
| The same keys in every list | 13 |
| Another frontend without rewriting the rest | 3, 6 |
| BibTeX for each item | 4, 8 |
| Metadata from an imported PDF, after studying Papis and Zotero | 2, 8 |
| Local LLM, using your existing tool | 9 |
| Backup and restore | 10 |
| Choice of data structure, safe names and paths | 4 |
| Simultaneous clients, conflicts, file versions, merging | 5 |
| C++ and CMake, small and well structured | 11 |

## 17. Decisions

- **Name:** bibterm.
- **License:** AGPL-3.0. It fits MuPDF directly and is the license Zotero uses.
- **Access:** one person per installation, and only through ssh.
- **Connection:** ssh stdin/stdout by default, with a forwarded socket as the second option.
- **Platform:** Linux first. macOS and Windows come later.

No design questions are open.
