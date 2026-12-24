# bibterm: progress report

Last updated: 2026-12-24. The design is in [PLAN.md](PLAN.md).

**Status: M1 is done.** bibterm works on one machine: items, files, collections, search, BibTeX and repair.
Next is M2, remote use over ssh.

## Milestones

| | Milestone | Status |
|---|---|---|
| M0 | Research and design document | Done |
| M1 | Build and local core: database, files, journal, types, collections, search, BibTeX, CLI | Done |
| M2 | Remote use over ssh and the forwarded socket | Not started |
| M3 | Versions, conflicts, notes, working copies, offline queue | Not started |
| M4 | PDF reading and metadata lookup | Not started |
| M5 | Backup, restore, check, prune | Not started |
| M6 | Search by meaning, questions, summaries, tags | Not started |
| M7 | Migration from Zotero and Papis | Not started |
| M8 | GUI | Not started, planned separately |

## M1: what was checked

`ctest --test-dir build -j4` runs all of this in 4 seconds, except the first and the last three rows.

| Check | Result |
|---|---|
| Builds with only a compiler and CMake | Yes, on fresh Debian 13 (GCC 14) and Debian 12 (GCC 12), without Python. The libraries were downloaded, and download and build took 2.5 minutes. The programs are 2.6 and 4.9 MB and need only the C library |
| Many clients write at once | 8 processes add 200 items that all want the same citation key, and 200 tags to one item: none lost |
| Many clients are the first ever to start | 10 rounds of 8: one library, nothing lost |
| The engine is killed while writing | 12 rounds of 5 writers: every confirmed item and file was there, and nothing needed repair |
| The disk runs full | The write is refused, everything confirmed is there, and it works again afterwards |
| Single damaged bits anywhere in the database | 101 places: each was either found and repaired or changed no stored content |
| Damaged or lost journal, database, search index | Repaired or rebuilt. An old or missing database is noticed and never replaced by an empty one |
| Damage in both copies | Reported as lost. Everything else keeps working |
| The data folder is moved | Works, and its old name appears in no file |
| The CLI, used the way a person would | 14 steps, including awkward file names |
| Memory and undefined-behaviour checkers | All tests pass, nothing reported |
| Library headers | Only from the pinned downloads. The clean build caught one that came from the system; fixed |
| Speed on this laptop's disk, 20,000 items | Import 8 to 15 s, show 10 ms, edit 25 ms, search 40 to 300 ms, full check 3 s, each including the start of the program |

Mistakes the tests and a second reading found, all fixed: damage at the end of the journal locked the
engine out of its own repair; a rebuild could drop an item whose citation key was taken; a list edit
could replace a text field; formulas in titles were exported wrongly; a mistyped data folder looked like
an empty library.

### Limits for now

- `check --repair` repairs records and history, not PDFs. That needs a backup (M5).
- Adding a PDF uses its file name as the title. Reading the PDF comes with M4.
- A name typed as "Jane Doe" is stored that way. BibTeX import turns it into "Doe, Jane".
- Search ignores case only for unaccented letters in `tag:` and in made-up fields. Normal words also ignore
  accents.
- There is no backup command yet, so keep the originals of what you add.

## Latest comments and what changed

1. **PDF quality:** the lookup is redesigned. It collects several clues, searches by title when there is
   no ID, and checks every result against the PDF. MuPDF replaces Xpdf.
2. **AI search:** designed as keyword and meaning search combined, with answers that cite pages.
3. **Access:** settled. ssh handles it, and the engine has no users or passwords.
4. **License:** settled. AGPL-3.0, because the project is open source and MuPDF uses it.
5. **Name:** settled. bibterm, formerly "zoterm". The project folder keeps its old name.
6. **Platform and connection:** settled. Linux first, other systems later. ssh stdin/stdout is the default.
7. **Any frontend:** the engine now covers everything a GUI needs, including page images, live updates
   and background jobs. The CLI is limited to the same public protocol.

## Earlier comments

1. **Data folder location:** set with `--data`, `BIBTERM_DATA` or `bibterm-engine init`.
2. **Backup location:** a target inside the data folder is refused, and one on the same disk gives a
   warning.
3. **Relative paths:** file locations are not stored at all. Files are found by their hash.
4. **Restore on another server:** works under any path and user by design, and is the acceptance check
   for M5.
5. **Database or files:** changed to your suggestion. SQLite holds the details as JSON, so unknown
   fields need no preparation and stay searchable. Files stay on disk. Checksums and a plain-text
   journal were added for repair.
6. **Dependencies:** all are built from source at fixed versions, with no system libraries.
7. **Python:** still not needed. The plan now has rules that avoid venv clashes if a helper ever is.

## Tested earlier with throwaway prototypes

These ran outside the project, before M1.

| Question | Result |
|---|---|
| Are unknown fields searchable fast enough? | 20,000 items, 300 made-up field names: 1 to 44 ms |
| Do killed writers lose data? | 30 killed, about 278,000 confirmed writes, none lost |
| Is a copy taken during writes complete? | Yes, with six active writers, and it opened after being moved |
| Does SQLite notice silent damage in a record? | No, 0 of 40. A checksum per record noticed 40 of 40 |
| Do the libraries build from source and work? | Yes. A 6 MB program needing only the C library |
| Does MuPDF build from source? | Yes, in under 3 minutes, needing only the C library |
| Which engine reads text best? | About equal on 154 PDFs. Xpdf refused 4 "no copying" files |
| How many PDFs are identified? | 184 of 247 right, 50 left to ask, 13 unanswered by Crossref, none wrong with the final rules |
| How does Papis's method compare? | 4 of 247 |
| Does search by meaning help? | Yes for full sentences (88% against 75%), not for a few words |
| Is a vector database needed? | No. 200,000 passages compared in 20 ms |
| Do Python environments clash? | Yes in four careless setups. The planned rules avoid them |

Earlier research: the Papis, Zotero and translation-server sources, the `llm` tool, and lookups
through doi.org, Open Library and Crossref.

## Not tested yet

- Power loss. The tests stop programs, not the computer.
- Building on ARM. macOS and Windows come later.
- Books with ISBNs, and text recognition for scanned pages.
- The local LLM as a lookup step, and calling your llama-server from an engine.
- The last lookup rule on PDFs it has not seen. It was added after the fresh set showed the problem.
- Reading highlights and comments from PDFs.

## Waiting for you

Nothing.

## Next step

M2: `bibterm connect HOST`, the same tests through a real ssh connection, and the forwarded socket.
