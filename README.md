# MetaFS (C++ Implementation)

A metadata-focused filesystem per the MetaFS specification
([docs/spec/](docs/spec/), extracted from <https://metafs.org>, CC BY-SA 3.0,
René K. Müller): free-definable, fully indexed JSON metadata per item,
content-addressed data storage, MongoDB-Query-Language-style search, full-text
search, trash, fsck — implemented in C++ (and C where needed) for Linux with a
Clean Architecture core.

## Features

* **Database API** (port): SQLite (default/testing), PostgreSQL, MariaDB —
  the core never touches vendor SQL APIs.
* **Storage API** (port): local content-addressed filesystem storage, S3.
* **Access API** (port): the single API used by the C++ library, the CLI,
  FUSE, the network client/server and the web server.
* **Auth API** (port): SQL-backed user database (PBKDF2), swappable (LDAP
  later).
* Multi-user with per-item `mode` authorization; sessions; JWT for the web.

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

Options:

| Option | Default | Description |
|--------|---------|-------------|
| `METAFS_BUILD_FUSE` | ON if FUSE3 found | FUSE filesystem (`metafs-fuse`) |
| `METAFS_BUILD_WEB` | ON if OpenSSL found | Web server (`metafs-web`) |
| `METAFS_WITH_POSTGRES` | OFF | PostgreSQL database adapter |
| `METAFS_WITH_MARIADB` | OFF | MariaDB database adapter |

Dependencies: CMake ≥ 3.16, C++17 compiler, SQLite3, OpenSSL, zlib
(thumbnails, `marc +z` archive compression). Optional: FUSE3, libpq,
libmariadb.

## Tools

| Tool | Milestone | Description |
|------|-----------|-------------|
| `mfs` | 2 | CLI: volumes, ls, find, meta, tag, get/put, rm/trash, dup, fsck, fsinfo, hist |
| `metafs-fuse` | 3 | mount a volume (local or remote) via FUSE3 |
| `metafs-server` | 4 | network Access API server (JSON over TCP) |
| `mfs --remote host:port` | 5 | all CLI subcommands over the network |
| `metafs-web` | 6 | HTTP/REST server with JWT auth |

## Documentation

* [docs/spec/](docs/spec/) — extracted MetaFS specification (source of truth)
* [docs/personas.md](docs/personas.md) — user personas, use cases, and gap
  analysis (data hoarder, student, researcher, developer, CAD designer,
  family archivist, agentic AI)
* [docs/plans/milestones.md](docs/plans/milestones.md) — milestone plan
* [docs/plans/architecture.md](docs/plans/architecture.md) — Clean
  Architecture: entities, ports, use cases, adapters
* [docs/plans/security.md](docs/plans/security.md) — security plan

## License

Code in this repository is licensed under the MIT License (see
[LICENSE](LICENSE)).

The extracted specification documentation in `docs/spec/` retains its
upstream license: CC BY-SA 3.0, © MetaFS.org / René K. Müller
(2013–2019). MIT is compatible with using and redistributing that
documentation under its own CC BY-SA terms; the two licenses apply to
disjoint parts of the repository.
