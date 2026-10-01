# MetaFS C++ Implementation — Milestone Plan

Implementation of the MetaFS specification (see `docs/spec/`) in C++/C for
Linux, following Clean Architecture.

## Milestone 0 — Documentation & Scaffolding (done)

* Extract documentation from metafs.org into `docs/spec/` (CC BY-SA 3.0,
  attribution preserved).
* CMake project scaffolding: root `CMakeLists.txt`, `cmake/` helpers, targets
  for core library, adapters, CLI, FUSE, network server/client, web server,
  unit tests.

## Milestone 1 — Metadata in SQLite, data on filesystem, unit-tested APIs

* **Database API (port)**: `metafs::db::ItemRepository`, `UserRepository`,
  `SessionRepository` — pure interfaces in `src/core/ports/`. No vendor code
  in the core.
  * Adapters: **SQLite** (default, testing), **PostgreSQL**, **MariaDB**
    (compile-time optional; schema-compatible).
* **Storage API (port)**: `metafs::storage::Storage` — pure interface.
  * Adapters: **LocalFilesystemStorage** (content-addressed files under the
    volume dir, sharded by hash prefix), **S3Storage** (minimal S3 REST client,
    path-style, optional).
* **Access API (use-case layer)**: `AccessService` — the single API all
  consumers (C++ library, CLI, FUSE, network, web) use: volume create/mount
  metadata, item CRUD, metadata get/set, tags, queries (MQL subset), FTS,
  trash, fsck, histogram.
* Metadata as JSON (own minimal JSON value type), system keys `uid, otime,
  ctime, mtime, atime, utime, size, hash, mime, name, parent, type, tags,
  mode` per the Handbook fundamentals.
* Query language: subset of MongoDB Query Language (`$eq, $gt, $gte, $lt,
  $lte, $ne, $exists, $regex, $and, $or, $not, $nor`) implemented in the
  use-case layer (works on any Database adapter) — per the Programming Guide.
* Full-text search index (inverted word index) in the Database port
  (`findFullText`), kept in sync on item create/update/delete.
* Security basics: SHA-256 content hashing, PBKDF2-HMAC-SHA256 password
  storage (from the crypto port), constant-time comparisons.
* **Unit tests** for JSON, crypto, SQLite repository, storage adapters,
  query engine, AccessService, AuthService (milestone-tested via CTest).

## Milestone 2 — CLI tool

* `mfs` executable with subcommands mirroring the upstream tool suite:
  * `volume create/list/drop` (metafs)
  * `ls [-l|-j|-o fmt]`
  * `find <term|key:term|key>/regex/i>` with smart values (`10MB`, `~2014`,
    `5..10M`, `2hr ago`, `30%`)
  * `meta --key=val|--key=|key`
  * `tag +tag/-tag/=tags`
  * `get/put/rm/undelete/purge/cp/dup`
  * `fsck [data|metadata|hash]`
  * `fsinfo`
  * `hist key:` (histogram, `mfind -H`)
* Works directly against the Access API (library mode).

## Milestone 3 — FUSE filesystem

* `metafs-fuse <volume> <mountpoint>` daemon using FUSE3 (optional build,
  `METAFS_BUILD_FUSE`).
* Implements getattr, readdir, mkdir, unlink, rename, open/read/write (via
  Storage port), mknod/create, truncate, utimens, statfs; maps paths to
  `parent`/`name` metadata; updates `size/hash/mime/utime/mtime/atime`.
* All operations go through the Access API — no direct DB/storage calls.

## Milestone 4 — Network Access API (server/client)

* `metafs-server`: TCP server speaking a length-prefixed JSON RPC protocol
  (message type + JSON payload) exposing the Access API.
* Authentication: SQL-backed user database via the Auth port (see security
  plan), salted PBKDF2 password verification, per-session random tokens.
* Authorization: per-volume and per-item access control (owner/group/world
  via `mode` + `owner` metadata).
* Optional TLS (if built with OpenSSL).

## Milestone 5 — Network in CLI and FUSE

* CLI `--remote host:port --volume v` (plus `--username`) routes every
  subcommand through the network client (same Access API surface).
* FUSE builds with the same remote client: mount a remote volume locally.
* Credentials via prompt or `METAFS_PASSWORD` env / `~/.metafs/credentials`.

## Milestone 6 — Web server

* `metafs-web`: HTTP/1.1 server (optional build, `METAFS_BUILD_WEB`) using the
  network Access API client.
* Endpoints modeled on the upstream REST API: `GET /` (volumes), `GET
  /{volume}/` (datasets), `GET /{volume}/items?{find/sort/limit/skip/count}`,
  `GET /{volume}/files/{uid}` (content), plus auth endpoints.
* **Authentication: JWT** (HS256) issued via `POST /auth/login`, with claims
  `sub` (user), `exp`, `iat`; the web server validates JWTs and performs
  Access-API login on the backend; refresh tokens via the Auth port.
* Binds loopback by default; binding other addresses requires explicit
  configuration (see security plan).

## Milestone 7 — Zotero-inspired features (relations, concurrency)

Study of Zotero (github.com/zotero/zotero) produced a feature gap list;
the milestones below close the gaps that fit MetaFS. Search, saved
searches, trash, duplicates, version chains, volume sharing, and citation
resolution already match or exceed Zotero — no work needed there.

* **Related items (n-ary symmetric links).** Zotero's "Related" tab links
  any two items in a library; links are symmetric (A→B implies B→A) and
  not transitive. MetaFS only has tree (`parent`) and linear version
  (`next`/`prior`) relations today. Implement as a `related` metadata
  key holding an array of uids, maintained symmetrically by the
  AccessService (`itemRelate`, `itemUnrelate`, `itemRelated`), same-volume
  only. CLI: `mfs relate <uid> <uid>...`, `mfs unrelate`, `mfs related
  <uid>`. Searchable via MQL as an ordinary key.
* **Optimistic concurrency on metadata writes.** Zotero sync's conflict
  model rests on per-item version numbers checked on every write.
  MetaFS has the `version` key but never enforces it. `itemMetaSet`
  gains an optional expected-version parameter; a mismatch throws
  `Errc::Conflict`. CLI `mfs meta --expect-version N`, REST header
  `If-Unmodified-Version` (integer) mapped to the same check.
* **PDF/EPUB text extraction adapter** (done): built-in `TextProvider`s
  shelling out to `pdftotext` (PDF) and `unzip` (EPUB, tags stripped
  in-process), registered when the commands exist — no new linked
  dependency. The admin `METAFS_TEXT_CMD` provider (e.g. an OCR
  wrapper) takes precedence for its mimes.
* **Citation metadata interchange** (done): export of `citation.*`
  metadata to CSL JSON and BibTeX. Pure translator in
  `src/core/citation/` (no ports, no vendors); `itemExportCitation` on
  the Access API, CLI `mfs export <uid>... [--format bibtex|csl]`, RPC
  `item.exportCitation`, REST `GET /{vol}/citation/{uid}?format=`.
  BibTeX output imports straight into Zotero.
* **Collections convention** (done, ordered variant): an item with a
  `list` key (ordered array of uids) is a collection — playlists.
  `itemCollect`/`itemUncollect`/`itemCollection` on the Access API,
  CLI `mfs collect/uncollect/collection`, RPC `item.collect`. The
  unordered multi-membership grouping is still served by hierarchical
  tags (`proj/thesis`) plus saved searches.
* **Sync conflict reporting** (deferred): `mfs sync --report-conflicts`
  mode that reports version conflicts instead of silently picking a
  side.

## Item identity model (uid decoupled from the content hash)

Historically an item's uid *was* the SHA-256 of its content. That made
any two files with identical content the same item: re-importing a
file under another name silently moved and re-identified it (dropping
its metadata), two empty files could never coexist, and `mfs dup` could
never report anything.

The uid is now a fresh per-item identity (FNV/xorshift over a unique
seed, same 64-hex shape as before, generated by `uniqueUidHex` in
`AccessService`); the content hash remains the `hash` system key and
the storage address. Consequences:

* identical content may exist as separate items — `dup` reports live
  items sharing a hash, and the originals keep their names and tags;
* a re-put with the same name, parent and content refreshes the item
  in place (mtime/utime only — uid, version and metadata survive);
  different content under the same name supersedes as before
  (prior revision to trash, version chain linked);
* storage stays content-addressed (single copy per hash) — quota usage
  is logical (per-item) rather than physical;
* existing volumes need no migration: historical items keep their
  uid == hash values; new items simply get fresh identities.

## Testing strategy per milestone

* Every milestone: unit tests (`tests/`, CTest).
* FUSE: manual/integration script (mount in a temp dir, copy files, list,
  read).
* Network: in-process server + client test, loopback only.
* Web: HTTP-level tests against a loopback-bound server with JWT auth.

## Out of scope (documented, not implemented yet)

* Elasticsearch/MongoDB backends, MariaDB adapter, LDAP authenticator,
  and the MetaFS::Cloud distributed services. The ports (Database,
  Storage, Access, Auth) are designed so these can be added without core
  changes.

Previously listed here but since implemented: audio extraction for
WAV/FLAC/Ogg/M4A (durations + container tags, US-24), full-text search
over Office/ODF documents (docx/xlsx/pptx/odt/ods/odp via the
built-in unzip text provider, US-23), the `marc` +z modifier
(real zlib compression behind a Compressor port, MARCZ archive magic),
MP3 `audio.duration` extraction (Xing/Info VBR aware), the trigger
system (`src/adapters/triggers`), semantic analysis
(`analyze`/`search`), citation resolution (`cite`), marc archives
(`marc`), thumbnails (`thumb`), and the Geonames lookup
(`src/adapters/geo`).
