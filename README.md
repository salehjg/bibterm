# bibterm

A bibliography and file manager. An engine keeps your items, PDFs and notes; frontends only talk to it.
Everything is built from source and needs nothing but the C library at run time.

**Status:** early. It works on one machine. Remote use over ssh, PDF recognition, backup and AI search are
planned; see [docs/plan-base/PROGRESS.md](docs/plan-base/PROGRESS.md) and the
[design](docs/plan-base/PLAN.md). Until backup exists, keep the originals of what you add.

## Install

You need Linux, a C and C++20 compiler, CMake 3.24 or newer, and internet access for the first build.

```
cmake -B build
cmake --build build -j4
ctest --test-dir build -j4
cmake --install build --prefix ~/.local
```

To choose where your data is kept, run `bibterm-engine init --data DIR` first. Otherwise it goes to
`~/.local/share/bibterm`. You can move the folder at any time and run `init` with the new place.

## Use

```
bibterm add refs.bib --to HPC/GPU --tag imported
bibterm add paper.pdf title="A title" author="Doe, Jane and Lee, Kim" date=2024 gpu-model=H100
bibterm search sparse author:doe year:2020.. -tag:read
bibterm search 'in:"My papers/GPU" (type:thesis OR has:note)'
bibterm show | set | tag | attach | get | history | undo | rm  doe2024title
bibterm bib in:HPC -o refs.bib
bibterm type add poster name=Poster extends=presentation fields=session,board
bibterm check --repair
```

Any field name works and is searchable. `bibterm --help` and `bibterm COMMAND --help` list the rest, and
`bibterm --json ...` prints JSON for scripts.

## License

AGPL-3.0, see [LICENSE](LICENSE).
