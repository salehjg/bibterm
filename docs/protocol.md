# The bibterm protocol

This is for writing a frontend. Everything the `bibterm` command does goes through these methods, so a graphical
interface can do the same. `tests/protocol.cpp` plays such a frontend, uses every method below, and fails if one is
missing here.

## Connecting

Start `bibterm-engine --stdio` and talk to it through its standard input and output. On another machine this is
`ssh HOST bibterm-engine --stdio`. Or run `bibterm-engine --listen PATH` there and connect to that Unix socket, which
ssh can forward. A connection handles one request at a time, so open a second one for live updates. Any number may use
the same data.

1. Read until the line `BIBTERM/1` has passed. Anything before it was printed by the remote shell.
2. Call `hello`.

**A frame** is one byte for its kind, four bytes for its length (big-endian), and the data:

| Kind | Data |
|---|---|
| `J` | A JSON-RPC 2.0 message in UTF-8 |
| `B` | A piece of a file, at most 256 MB. If a message has `"bytes": n`, frames of this kind with n bytes in total follow it |

Requests are answered one after the other. This is a complete frontend in Python:

```python
import json, struct, subprocess

engine = subprocess.Popen(["bibterm-engine", "--stdio"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
for line in engine.stdout:
    if line == b"BIBTERM/1\n":
        break
else:
    raise SystemExit("The engine did not start")

def call(method, **params):
    data = json.dumps({"jsonrpc": "2.0", "id": 1, "method": method, "params": params}).encode()
    engine.stdin.write(b"J" + struct.pack(">I", len(data)) + data)
    engine.stdin.flush()
    kind, size = struct.unpack(">cI", engine.stdout.read(5))
    answer = json.loads(engine.stdout.read(size))
    if "error" in answer:
        raise RuntimeError(answer["error"]["message"])
    return answer["result"]

call("hello", device="my computer")
for item in call("item.search", query="", sort="-added", limit=20)["items"]:
    print(item["citekey"], item["fields"].get("title"))
```

## Errors

`error.message` is a sentence for the user. `error.data.code` is for the program:

| Code | Meaning |
|---|---|
| `invalid` | The request makes no sense, or a value is not allowed |
| `not_found` | There is no such record, file or page |
| `conflict` | Somebody else changed it first, or the name is taken. Nothing was changed |
| `damaged` | Stored data does not match its checksum |
| `unreachable` | A web service or language model does not answer |
| `failed` | Anything else, such as a full disk |

## Records

Everything except file contents is a record: a JSON object with `id`, `rev`, `created` and `modified`. Its `kind` is
one of these:

| Kind | Properties |
|---|---|
| `item` | `type`, `library`, `citekey`, `fields`, `tags`, `collections`, `files`, `trashed`; and `lookup` with `status` and `suggestions` while it is not identified |
| `library` | `name` |
| `collection` | `name`, `library`, `parent` |
| `type` | `name`, `extends`, `fields`, `bibtex`, `aliases` |
| `search` | `query` |
| `setting` | Any. `main` holds the settings of bibterm; a frontend can keep its own in a record of its own |

`fields` may have any name in lowercase. A value is text, a number or a list of texts.

| Method | Parameters | Result |
|---|---|---|
| `hello` | `device`: name for the history | `protocol`, `version`, `data` (ID of this data), `methods` |
| `record.get` | `kind`, `id` | The record. For items, `id` can also be the citation key or the start of the ID |
| `record.list` | `kind` | All records of this kind |
| `record.create` | `kind`, `record`, `files` | The new record |
| `record.edit` | `kind`, `id`, `changes` | The changed record |
| `record.remove` | `kind`, `id` | `true`. For the trash, set `/trashed` of an item instead |
| `record.history` | `kind`, `id` | All earlier states with `time` and `device` |
| `record.undo` | `kind`, `id` | The record as it was before its last change |
| `changes.wait` | `after`: last number seen, `timeout` in seconds | `last` and `changes`, each with `seq`, `kind`, `id`, `name`, `device`, `time` |

**To create something safely**, pick a random `id` yourself. If the connection breaks and you repeat the request, you get
`conflict` instead of a second copy.

**`changes`** is a list. All of them happen, or none:

- `{"path": "/fields/title", "old": "A", "new": "B"}` replaces a value. If the value is not `old` any more, the answer
  is `conflict`, and `error.data.detail` lists `path`, `current` and `yours`. Leave out `old` if there was no value,
  and `new` to remove it.
- `{"path": "/tags", "add": "hpc"}` and `{"path": "/tags", "remove": "hpc"}` change a list. These cannot conflict.

**`changes.wait`** answers as soon as there is something new, also from other clients. Sending the next request ends the
wait.

## Finding items

| Method | Parameters | Result |
|---|---|---|
| `item.search` | `query`, `sort`, `limit` (-1: all), `offset` | `total` and `items` |
| `item.count` | `query`, `by`: `type`, `library`, `year`, `tag`, `collection` or `field` | List of `value` and `count` |
| `item.duplicates` | | Groups of `items` that seem to be the same |
| `type.get` | `id` | The type with inherited `fields`, for a form |
| `collection.tree` | `library` | All collections in the order of a tree, each with `path`, `depth` and `count` |
| `collection.find` | `path` such as `HPC/GPU`, `library`, `create` | The collection |

`sort` is `title`, `author`, `date`, `journal`, `type`, `citekey`, `added` or `modified`, with `-` in front for descending
order. Items without this value come last.
Section 7 of [the plan](plan-base/PLAN.md) describes queries.

## Files

A file of an item has `id`, `name`, `role` (`main`, `attachment` or `note`) and `versions`. A version has `id`, `hash`,
`size`, `parents`, `device` and `time`. The current version is the one that is nobody's parent. If there are several,
two people edited the file at the same time, and the user has to decide.

| Method | Parameters | Result |
|---|---|---|
| `blob.put` | Contents follow the message | `hash` |
| `blob.get` | `hash`, and for a part `offset` and `length` | `size` and `hash`; contents follow |
| `blob.missing` | `hashes` | Those that the engine does not have yet |
| `file.add` | `item`, `file` with `hash`, `name`, `role` | The item |
| `file.commit` | `item`, `file`, `hash`, `parents`: IDs of the versions this one replaces | `item` and `version` |
| `file.edit` | `item`, `file`, and `name`, `role` or `remove` | The item |
| `file.merge` | `item`, `file` | `text` with both changes, number of `conflicts` marked in it, `parents` for `file.commit` |
| `file.pick` | `item`, `file`, `version` | The item, with this version as the current one |
| `file.keep-both` | `item`, `file` | The item, with two files |

**To save a file**, send its contents with `blob.put`, then name the result in `file.commit`, with the version that was
opened as its parent. Nothing is overwritten this way, whatever others did in the meantime.

## Reading documents

These take `hash` and `name` of a file. Pages start at 1. A `box` is left, top, right and bottom in points (1/72 inch).

| Method | More parameters | Result |
|---|---|---|
| `page.image` | `page`, `dpi` | `size`; a PNG follows |
| `page.text` | `page` | `size` of the page, `blocks` of lines with `text` and `box`, `links`, `annotations` |
| `file.outline` | | `pages` (their number), `info` and `outline` |
| `file.annotations` | | List with `page`, `type`, `text`, `author`, `box` |
| `file.text` | | Text of all `pages`; `problem` is `scanned` if there is almost none |

## Importing and exporting

| Method | Parameters | Result |
|---|---|---|
| `item.import` | `source`: `{"file": {"hash", "name"}}` or `{"id": DOI, arXiv ID or ISBN}`; `defaults`: a record; `again`; `later` | `status` and `item` |
| `item.lookup` | `id` | `status` and `item` |
| `item.citations` | `id` of an item, or `openalex` of a work from such a list; `direction`: `citing` or `cited`, `query`, `sort`: `date`, `cited`, `title`, `author` or `journal`, `limit`, `cursor`, `collection`, `key` | `total`, `works`, `left_out`, and `cursor` for the next page |
| `item.merge` | `id`, `into` | The item that stays. It gets the files, tags and collections of the other one, and the fields that it lacks. The other one goes into the trash; `record.undo` brings it back |
| `item.accept` | `id`, `suggestion`: its ID, or empty for "none of them" | The item |
| `bibtex.import` | `text`, `defaults` | `added` citation keys and `problems` |
| `bibtex.export` | `query` | Text |
| `csl.export` | `query` | CSL-JSON |

`status` is `found`, `unsure` (the user should pick a suggestion), `unknown`, `retry` (a service did not answer; the
engine repeats it later), `exists`, `attached` (the file was added to an item that was there) or `added` (without a
lookup). An item that `exists` still gets the collections and tags in `defaults`. With `later`, no service is
asked now, and the file is identified in the background.

If an item that came as a file is identified later, and its work is there already, `item.lookup` and `item.accept` merge it
into that item and return it; then `item.lookup` has the status `attached`.

**`item.citations`** asks openalex.org for works that cite an item, or that it cites. What the `collection` has already
is `left_out`; without one, what the library has. Each work has an `id` (its DOI, or empty), its ID at `openalex`, a `record`, the number of
times it is `cited`, and an `item` if it is elsewhere in the library. By `author` or `journal`, all works come at once,
but if there are more than 1,000, only the newest; then `partial` is true. To add one, give it to `item.import` as the
`source`. The `key` for OpenAlex is optional and not stored.

## Language model

| Method | Parameters | Result |
|---|---|---|
| `ai.status` | | `ai` and `embedding`, each `null` or with `works`; `waiting` items |
| `ai.search` | `question`, `query`, `limit` | `passages` with `item`, `file`, `page` and `text` |
| `ai.ask` | `question`, `query`, `stream` | `answer` with references such as `[2]`, and `passages` with their `number` and `cited` |
| `ai.summary` | `id`, `stream` | Text. Nothing is stored |
| `ai.tags` | `id` | List of tags. Nothing is stored |

With `"stream": true`, messages without an ID arrive before the result:
`{"method": "ai.text", "params": {"text": "..."}}`. Sending another request stops the model.

## Looking after the data

| Method | Parameters | Result |
|---|---|---|
| `setting.list` | | What can be set: `name`, `title`, `help`, `kind` (`choice`, `text`, `number`, `file`, `long`), `default`, `value` |
| `data.info` | | `machine`, `path` of the data folder, its size in `bytes`, what is `free` on that disk, and `items` |
| `data.create` | `path`, `resume`: an unused library may be there already | The full `path`. An empty library in a new folder. It is not used yet |
| `data.move` | `path`, `stream` | `path`, `used` as for `data.use`, `items`, `files`, and how many were `lost` before. All other clients have to connect again. With `stream`, messages `{"method": "progress", "params": {"text": "..."}}` arrive before the result |
| `data.use` | `path` | `used`. From now on, for all clients of this machine. `false` if the client named the folder itself, and so has to name the other one from now on |
| `data.wipe` | `confirm` | Without `confirm`, only what there is: `items`, how many of them are `trashed`, `files`, `collections`, and the text for `confirm`, such as `delete 14 items`. With exactly this text, all of it is deleted for good, also settings, types and the history. Let the user type it. Afterwards the `data` of `hello` is another one, and everybody has to connect again |
| `work.status` | | How many items wait for `text`, `lookup` and `passages` |
| `check` | `repair` | `items`, `files`, `problems` and `lost` contents |
| `reindex` | | `true`. Builds the search index again |
| `prune` | `really` | Old `versions`, and unused `contents` with their `bytes`. Removes them only with `really` |
| `backup.status` | | `changes` since the last backup, and its `time`, `device` and `days` |
| `backup.check` | `folder`, `probe`: name of a file you put there | `same_disk`. An error if the folder is part of the data |
| `backup.done` | `last` from the snapshot | `true` |
| `snapshot.get` | | List of `files`, `counts`, `last`, `hash`, `size`; a copy of the database follows |
| `snapshot.restore` | `hash`, `check`; the copy follows the message | `items` and `missing` files. Only into an empty data folder |
