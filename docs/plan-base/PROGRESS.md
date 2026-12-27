# bibterm: progress report

Last updated: 2026-12-25. The design is in [PLAN.md](PLAN.md).

**Status: M1 to M8 are done.** bibterm reads and identifies PDFs, works on one machine, over ssh and offline, has backup,
restore and repair, answers questions from your library with a local LLM, takes over libraries from Zotero and Papis,
finds the works that cite an item, and has a full-screen frontend beside the commands.

## Milestones

| | Milestone | Status |
|---|---|---|
| M0 | Research and design document | Done |
| M1 | Build and local core: database, files, journal, types, collections, search, BibTeX, CLI | Done |
| M2 | Remote use over ssh and the forwarded socket | Done |
| M3 | Versions, conflicts, notes, working copies, offline queue | Done |
| M4 | PDF reading and metadata lookup | Done |
| M5 | Backup, restore, check, prune | Done |
| M6 | Search by meaning, questions, summaries, tags | Done |
| M7 | Migration from Zotero and Papis | Done |
| M8 | Full-screen frontend in the terminal; works that cite an item | Done |

## Deleting everything

Asked for by the user: `bibterm data wipe`, and "Wipe the library" in the full-screen frontend. It shows what there is and
wants words such as `delete 14 items`, which the engine checks.

| Check | Result |
|---|---|
| Records, history, journal, files, texts, search index, passages, leftovers of repairs | Nothing of them is left in any file of the data folder |
| Enter alone, `y`, another number, or an item added in the meantime | Refused, and nothing changes |
| Killed at any moment, 24 times in each run | Each time everything is there, or nothing |
| Three programs that write meanwhile | They are told to connect again. What they confirmed afterwards is all there |
| A library with a damaged record | Can be deleted, too |
| Restoring the backup into the empty library | Everything is back |
| `backup --keep` into the folder of a deleted library | The old backups stay |

A review found a mistake before it was in use: cleaning up again after a disk error would have removed files that were
added in the meantime. Now it keeps what any item refers to, and a test holds that.

## Command palette, settings, data folder and backups

| Check | Result |
|---|---|
| Every action and collection by its name; all keys as before | Found; a test holds the keys as they are |
| What a list says it cannot do | It does not do it, in eleven lists |
| Settings, data folder, backup, restore, check, repair and cleaning up in the full-screen frontend | Each works from the palette and from "Settings" and "Data and backups" on the left, and also with a command |
| Moving while four programs write | 618 confirmed entries, none lost; they go on in the new place |
| Moving, killed 140 times at any moment, also in the last step | Each time one complete library that works, and nothing left behind |
| Restoring into a new folder, killed at five moments | The library in use stays the same, and the next attempt succeeds |
| Release, sanitizer and thread sanitizer builds, clean Debian 12 and 13 | All tests pass, nothing reported |

This found two older mistakes: an answer of the terminal itself could clear a message or cancel a question, and a list was
drawn scrolled down before its height was known.

## Folders of PDFs, and one item for each work

| Check | Result |
|---|---|
| Five real PDFs from arXiv, with three entries from a `.bib` file, two of them for the published versions | Four go to their items, one is new |
| A second version of a PDF | An attachment of the same item; the same content is not added again |
| A PDF that is identified later: by the user, by a new lookup, in the background | Merged into the item that was there. Its fields stay, and nothing is lost |
| Uploading a file that was opened before its item was merged; taking the merge back | Goes to the item that stays; both are there again |
| 300 PDFs into 3,000 items, without lookups | 5.6 s; again, when all are there: 0.7 s |
| Services that do not answer | After three files, the rest is added at once and identified later |

## Marking everything, and copying (asked for by the user)

| Check | Result |
|---|---|
| `v` on a collection of 450 or 500 items | All are marked. Before, only those that were loaded, 200 at a time |
| Copy titles, DOIs, paths of PDFs | In the order of the list; the clipboard and the file have the same text; items without one are counted |
| 490 PDFs | All paths exist; 2.5 s the first time, and at once after that |
| A PDF that the engine cannot read | The others are copied, and the message names it |
| Marks after going to another collection | Gone. Before, they stayed without being visible, and actions would have used them |

GNOME's terminals do not support the clipboard sequence, for safety, so `y` did not reach the clipboard there; now it uses
`wl-copy` as well. Changed copies
are noticed by the times, size and number of the file, and read only if these differ: otherwise hundreds of PDFs would be
read after every change in the library.

The tests that depend on how fast the disk is now wait for enough writes.

**Moving the data never ended while others wrote without a pause**, if the disk was slow: it waited for a moment without
changes. Nothing was lost. Now it stops waiting when it no longer gets closer, and adds the rest in the last step, which
keeps the others waiting. With four programs that write all the time: 8 s instead of 35 s.

## After the command palette
**Notes could not be written on a machine without `vi`** (reported by the user), if no editor was set: the reason was
replaced at once by "Nothing was changed". Now `bibterm-tui` asks once which of the installed editors to use and remembers
it, and the reason stays on the screen if one does not start. Tested with real vim, with an editor that does not exist,
and with none set.

## After M8
**Adding a PDF from arXiv could take more than 2 minutes** (reported by the user). doi.org sends arXiv's IDs to a service
that then took 31 to 54 seconds, while bibterm gave up after 25 and tried three times. In the full-screen frontend,
nothing else worked in the meantime.

| Check | Before | Now |
|---|---|---|
| Adding this PDF | 133 s | 0.5 s |
| The records of 8 arXiv papers from both sources | | Identical |
| A service that does not answer | Asked three times | Asked once, then the other source; after 30 s the item is added and identified in the background |
| Other keys while something is looked up | Waited | Work; the top line shows what is not finished |

**Sorting and items without files** (asked for by the user):

| Check | Result |
|---|---|
| Items by date added, title, author, year, journal, type, citation key, last change; files and citing works in their own ways; each also reversed | The right order, with accents and without the value at the end |
| 1,795 works that cite a paper, by author, from the real OpenAlex | 13 s, and a remark that only the newest 1,000 are sorted. 27 works: at once |
| Enter, `→` or `o` on an item without files | Opens its DOI, arXiv page or address. Only web addresses are ever opened |

**Citations of citations, and one look for all items** (asked for by the user):

| Check | Result |
|---|---|
| `c` on works that are not in the library, four levels deep, in both directions, also with the real OpenAlex | Each level shows the right works. `h` returns to the same line with the marks |
| Adding from level 3 | Only what is marked there; all lists are closed, and the new items are at the top |
| Title, year, authors and type, cell by cell, in terminals of 80, 120 and 200 columns | In their columns, colours and styles, also with Chinese titles, and nothing over the edge |

This found two older mistakes: the text inside a frame had the colour of the frame, and a list could stay scrolled down
although there was room for all of it.

**A backup into a new folder that is killed within its first milliseconds** left a file there, and the next backup then
refused the folder. In 400 more such attempts, 39 of them at this moment, every next backup worked.

## M8: what was checked

| Check | Result |
|---|---|
| Moving, searching, marking and clearing with the same keys in six lists: collections, items, files, citing works, choosing a collection, help | The same everywhere. No key has two meanings |
| Select an item, list what cites it, search, mark from two searches, add | Both marked works are in the collection and gone from the list. In another collection the same work is offered again, and adding it creates no second item |
| The real OpenAlex, with the engine on the real server | A paper with 290,657 citing works: the first 100 after about 2 s, a search among all of them 1,608. The key is not stored there |
| Finding items by DOI, arXiv ID, PubMed ID or title only | 7 of 7. A wrong year, a wrong author, an invented title and an unknown DOI are refused |
| Terminals from 200 x 60 down to 40 x 10 | The list is always there; side by side, or one side at a time |
| 3,000 items over ssh | The first 200 at once, the rest while scrolling, `G` goes to the last one |
| Another client changes something, also while an editor is open | It appears, and the cursor stays on its line |
| The engine is killed | A message, and the next key works again |
| Threads, checked with the thread sanitizer | Nothing reported |
| Release and sanitizer builds, clean Debian 12 and 13 without internet | All tests pass, nothing reported |

These tests found five mistakes, all fixed: `bibterm add` refused texts longer than a file name; works without a DOI and
with a short title were not recognized as being here; what happened while an editor was open was lost; a broken
connection was sometimes not reported as such, so the program did not connect again; and books whose authors OpenAlex
lists in another order were not found.

**What changed for frontends:** opening files, writing notes, uploading and editing fields moved from the CLI into the
shared client code. The engine now builds the tree of collections. The CLI kept only its arguments and output.

## Before M8: the protocol for any frontend

| Check | Result |
|---|---|
| A test client that plays a graphical interface | It uses every method, and nothing it needs is missing |
| The same calls again, about 850 times, each with one wrong value | The engine answers each one, and the data stays sound |
| [The description of the protocol](../protocol.md) | A test fails if it lacks a method. Its example program runs as printed |
| All tests on a computer without internet | They pass |
| The real server over an artificially slow line: 0.3 s for a round trip, 1 Mbit/s | Everything works. A command takes about 3.5 s, almost all of it for ssh to connect, which `ControlMaster` avoids. Adding a 400 KB PDF takes 8 s |
| 24 connections, 15 of them cut at a random point of an upload | Nothing confirmed was lost, no partial file stayed, and repeating the command worked each time |
| All tests, 15 times in a row under load | No failure |
| Release and sanitizer builds, clean Debian 13 and 12 | All tests pass, nothing reported |

This found two mistakes, both fixed:

- The engine stored the origin of a file version in the wrong form if a client sent it so. It now refuses that.
  bibterm's own commands always sent the right form.
- The limit of 20 minutes for one answer of a language model had no effect, so a server that never stops sending was
  never cut off. The sanitizer build had reported the cause since M6, and I had overlooked it. Now any such report makes
  the test fail.

It also showed that one test of M5 proved nothing: it was meant to kill a backup, but killed only the shell around it.
It is corrected, and 40 real kills confirmed what the report had claimed.

The tests of M7 did not compile on Debian 12, although this report said they did when M7 was committed. bibterm itself was not
affected. It is corrected here.

## M7: what was checked

The libraries were made with the real programs, Zotero 11.0 and Papis 0.16.1.

| Check | Result |
|---|---|
| A Zotero library with nested collections, a group, 10 item types, notes, highlights, linked and missing files, related items and trash | 14 of 14 items, 11 of 11 places in collections, 14 of 14 creators, all tags, notes and files. A separate script looked for each value of Zotero's database in bibterm and found all; `arXiv:2101.00001` is now stored as prefix and number, as in BibTeX |
| A Zotero library with 3,000 items, 1,500 notes and 150 collections | All 325,490 values are there. 8 s on one machine, 17 s to the real server over ssh |
| Zotero's own files before and after | The same, byte for byte |
| Zotero is open, or its last changes are not yet in its main file | They are taken over, too |
| A Papis library with folders, notes and several files | Everything is there |
| Interrupted halfway, and repeated | It goes on where it stopped, and nothing is there twice |
| A citation key that is already used here | The item gets another key, and the user is told |
| Release and sanitizer builds, clean Debian 13 and 12 | All tests pass. The sanitizer reported one mistake that was noticed only later, see above |

## M6: what was checked

| Check | Result |
|---|---|
| Finding passages: 43 questions about random passages of 96 real papers, in other words and many languages | Among the 12 passages found: the right paper 86% by words only, 95% with a small English model, 100% with a small multilingual one. The exact page: 72%, 77%, 91% |
| Real answers of `qwen3.6-35b-a3b` on the user's server to 24 of these questions, with the English model | 22 cite the right paper, 16 the exact page. All 52 cited passages are on the page the answer names |
| A question the library cannot answer | The model says so, and bibterm warns that no source is named |
| An answer that cites a passage or page that does not exist | The number becomes `[?]`, with a warning |
| A server that is off, refuses the key, is still loading, breaks off, sends nonsense, thinks aloud, does not stream, or never stops | A clear message, or the right answer. Stopping the request also stops the model |
| The key | Only its path is stored. It is in no file of the data folder |
| Titles found by the model, for 84 papers that the rules could not identify | 1 more identified, none wrong |
| 200,000 passages, about 5,000 papers | Found in 0.1 to 0.5 s |
| Release and sanitizer builds, clean Debian 13 and 12 | All tests pass. The sanitizer reported one mistake that was noticed only later, see above |

These tests also showed that whole paragraphs were sometimes looked up as titles, which took the services ten seconds
each, and that searches came faster than Crossref allows. Both are fixed, and no identification changed.

## M5: what was checked

| Check | Result |
|---|---|
| Restore under another path, user and home folder | Every record, its whole history, all versions and all files are the same. The old path appears in no file, neither in the new data folder nor in the backup |
| The same between this laptop and the real server, 1,000 items with files | Backup 3.2 s, a second one 0.2 s, restore 3.3 s; identical |
| Restore into a library that is in use | Refused, nothing changed |
| Damaged and missing files | Found by `check`, brought back by `check --repair-from` |
| Damage in the library during a backup, or in the backup itself | Reported. Good copies are never replaced, a damaged snapshot is not restored, `--verify` repairs damaged copies |
| The backup is killed at 40 random moments, 38 of them while it copied files | Never listed as a snapshot, and the next backup completes it |
| Four clients add items while three backups run | No writer is disturbed. Each snapshot restores to a library that passes all checks |
| A restore is stopped halfway | The library is still empty and sound, and the restore can be repeated |
| Targets inside the data folder, also through a link, around it, or with other files in them | Refused, nothing is left behind |
| `prune` | Removes only old versions and unused contents, keeps conflicts and everything from the last day |
| Release and sanitizer builds, clean Debian 13 and 12 | All tests pass, nothing reported |

The test found that lists had no fixed order for items added in the same second. Fixed.

## M4: what was checked

**Which paper is it?** Random open-access PDFs with known DOIs, in many languages:

| Set | Identified | Asks | Wrong |
|---|---|---|---|
| 245 papers, used to develop the rules | 199 (81%) | 46 | 0 |
| 96 fresh papers | 70 (73%) | 26 | 0 |
| 45 fresh books | 33 (73%) | 12 | 0, after a rule was added for the one mistake |
| 23 papers turned into scans | 17 | 4, and 2 waited for a service | 0 |
| 8 books by ISBN | 8 | | 0 |

The goal was no wrong record and at least 75%. All sets together reach 78%. The two fresh sets are slightly below
the goal, at 73%. The local LLM, which comes with M6, is meant to help with the rest.

| Check | Result |
|---|---|
| Damaged, empty and fake PDFs | Added without details; the engine is not affected |
| Documents with over 1,000 pages | Read to the end |
| Two papers on one page, a cited work in a footnote, a book and its chapter | bibterm asks instead of guessing |
| No connection, or a service that does not answer | The item is added and looked up again later |
| The same file or work again; a PDF for an item from a `.bib` file | Not added twice; the PDF is attached |
| Text of PDFs in the search | Read by a background process, also over ssh |
| Highlights and comments in a PDF | Found, with the text they mark |
| HTTPS | Expired, foreign, self-signed and untrusted certificates are refused. Works without certificates on the system |
| Building without Python | Works, even with a `python3` that always fails |
| Release and sanitizer builds, clean Debian 13 and 12 | All tests pass, nothing reported |

The checks found these mistakes, all fixed: columns of scanned pages were mixed; long scans would have been cut
off after 20 minutes; a book was taken for its first chapter; MuPDF's build used Python if it was there; a crash
of the PDF reader could have left parts of a document in the system's crash reports.

Reading a page takes a few milliseconds. Identifying a PDF takes 1 to 5 seconds, nearly all of it waiting for the
web services. Recognizing a scanned page takes about 3 seconds per language.

## M3: what was checked

Two devices share one library, and the engine is switched off to play "offline". The same test also ran with
a **real server over a real network**, through ssh.

| Situation from section 5 of the plan | Result |
|---|---|
| Two clients edit different fields, or the same field | Both saved; or a conflict that shows both values |
| Two devices edit the same note in different places | Two versions, flagged; `resolve` combines them without asking |
| Both change the same line | Both texts are marked in the editor. The marked text cannot be uploaded by accident |
| A PDF is annotated offline while the server copy changes | Two versions, flagged. The local copy is not replaced |
| Pick one, keep both | No version disappears, and undo works |
| A note written offline, also a new one | Waits, and `sync` uploads it |
| The file was removed while somebody edited it | The upload is refused with the place of the copy. After `undo` it works |
| An upload is repeated after a lost connection | No duplicate |
| An edit based on a version the server does not know, as after restoring an old backup | Kept as a separate version, flagged |
| The engine is killed during a write, ssh drops during an upload | Nothing confirmed is lost, and no partial file stays, also on the real server |
| Release and sanitizer builds, clean Debian 13 and 12 | All tests pass, nothing reported |

With the real server, a command takes 0.14 s without a shared ssh connection. A 100 MB file takes 1.2 s each
way; plain ssh needs 1.1 s.

The tests found one real mistake, now fixed: offline, `note` could open another note than online if an item has
several.

## M2: what was checked

The tests start an ssh server of their own, reachable only from this machine, with its own keys and home
folder. It prints a welcome text at each login, as many servers do.

| Check | Result |
|---|---|
| The whole CLI test from M1, through ssh and through a forwarded socket | Passes both ways |
| 6 clients at once while their engines are killed | Three systems, 109 engines killed, 425 confirmed items, none lost |
| The connection breaks during an upload | The client says so, the server discards the partial file, nothing needs repair |
| A 40 MB file there and back | Identical |
| Login shells on the server | sh, bash, dash, zsh, fish, ksh and tcsh |
| A data folder with a space, a quote and a `$` in its name | Works through all of these shells |
| ssh settings for interactive use: terminal, own command, port forwarding | Do not disturb it |
| A shared ssh connection (`ControlMaster`) | Works |
| Live updates | One client sees what another changes |
| The socket | Only your user can open it. A second engine on it is refused, and a leftover from a crash is replaced |
| bibterm missing on the server, server unreachable, data folder missing | A clear message each, and a connection that fails is not saved |
| Clean Debian 13 and 12, all tests of M1 and M2 | Pass, with OpenSSH of each system |
| Memory and undefined-behaviour checkers | All tests pass, nothing reported |

Time per command against the local ssh server:

| Connection | Time |
|---|---|
| Same machine, or a forwarded socket | 6 ms |
| ssh with a shared connection | 28 ms |
| ssh | 161 ms |

A real network adds its own delay to these.

## M1: what was checked

`ctest --test-dir build -j8` runs all of this and M2 to M5 in about 15 seconds, except the first and the last three rows.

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

- A record that is damaged in the database and in the journal can only come back by restoring a whole snapshot.
- A name typed as "Jane Doe" is stored that way. BibTeX import turns it into "Doe, Jane".
- Search ignores case only for unaccented letters in `tag:` and in made-up fields. Normal words also ignore
  accents.
- Backups are made when you run the command. For regular ones, put it into cron or a systemd timer.

## Latest comments and what changed

1. **PDF quality:** the lookup is redesigned. It collects several clues, searches by title when there is
   no ID, and checks every result against the PDF. MuPDF replaces Xpdf.
2. **AI search:** designed as keyword and meaning search combined, with answers that cite pages.
3. **Access:** settled. ssh handles it, and the engine has no users or passwords.
4. **License:** settled. AGPL-3.0, because the project is open source and MuPDF uses it.
5. **Name:** settled. bibterm, formerly "zoterm". The project folder has the new name too.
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
- Real scans, with dirt and crooked pages. The test scans were clean pictures of pages.
- The last lookup rule, about books and chapters, on books it has not seen.

## Waiting for you

Nothing.

## Next step

Everything in the plan is built, and the command palette as well. Ideas that came up, none of them started: showing which papers in the library cite each
other, macOS and Windows, and citation styles such as APA.
