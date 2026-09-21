# MetaFS C++ — Architecture (Clean Architecture)

## Layering

```
                ┌────────────────────────────────────────────┐
   Frameworks    │ CLI (mfs) │ FUSE │ net-client │ web-server │
   & Drivers     └─────┬──────────┬────────┬─────────┬──────┘
                    ┌──▼──────────▼────────▼─────────▼──────┐
   Interface       │ AccessAPI (IInputStream, IAccessApi)    │  ← "Access API"
   Adapters         │ LocalAccessApi (in-process)            │
                    │ RemoteAccessApi (RPC over TCP/TLS)      │
                    └──────────────┬────────────────────────┘
                    ┌──────────────▼────────────────────────┐
   Use Cases        │ AccessService │ AuthService │ QueryEng │
 (application)      │ FullTextIndex │ VolumeSvc   │ Fsync   │
                    └──────┬───────────────────────┬────────┘
                    ┌──────▼────────┐      ┌───────▼─────────┐
   Ports            │ db::ItemRepo  │      │ storage::Storage│
   (interfaces)     │ db::UserRepo  │      │ auth::Auth      │
   Entities  ─────► │ db::FtsRepo   │      │ crypto::Crypto  │
   (Item, JSON,     └──────┬────────┘      └───────┬─────────┘
   User, Query)            │                       │
                    ┌─────▼──────────────┐ ┌──────▼───────────┐
   Adapters          │ SqliteDatabase     │ │ LocalStorage     │
                    │ PostgresDatabase   │ │ S3Storage        │
                    │ MariaDbDatabase    │ │ OpenSslCrypto     │
                    └────────────────────┘ └──────────────────┘
```

Dependency rule: source-code dependencies point only inward, toward the
entities and use-cases. All vendor code (SQLite C API, PostgreSQL libpq,
MariaDB Connector/C, OpenSSL, AWS S3 HTTP, FUSE) lives in adapter libraries in
`src/adapters/`; the core (`src/core/`) is vendor-free and header-only
dependent on nothing but the C++ standard library.

## Entities (`src/core/entities/`)

* `Json` — minimal JSON value model (null/bool/number/string/array/object)
  with parse/serialize, dot-notation access, deep merge, `==`.
* `Item` — the metadata of an item: `Json` object plus typed accessors for
  system keys (`uid, name, parent, type, tags, mode, size, hash, mime, otime,
  ctime, mtime, atime, utime, owner, version, deleted`).
* `User` — id, username, salt/hash, is_admin, enabled.
* `Query` — MQL-subset query object (`$eq, $gt, $gte, $lt, $lte, $ne,
  $exists, $regex, $and, $or, $not, $nor`) evaluated against `Item` metadata.
* `Error` — stable error codes shared by all frontends
  (`METAFS_ENOENT, METAFS_EPERM, METAFS_EINVAL, ...`) mapping cleanly onto
  POSIX errno in the FUSE adapter.

## Ports (`src/core/ports/`)

Pure abstract interfaces (headers only):

* `db/ItemRepository.hpp` — item CRUD by uid; `findBy(Query, sort, skip,
  limit)`; `findByParent`; children listing; histograms
  (`distinct(key, range)`) with counts; trash semantics; item counting.
* `db/FtsRepository.hpp` — inverted index: `upsert(uid, words)`, `remove(uid)`,
  `find(word) -> [uid]`.
* `db/UserRepository.hpp` / `db/SessionRepository.hpp` — user and session
  storage (network mode only).
* `storage/Storage.hpp` — `put(uid, hash, stream, size)`, `open(hash)` →
  `IInputStream`, `remove(hash)`, `exists(hash)`.
* `storage/IInputStream.hpp` — abstract stream (no `<iostream>` vendor
  dependency in core; concrete adapters use POSIX/libc).
* `auth/Authenticator.hpp` — `verify(username, secret) -> Result{userId,
  isAdmin}`; `hashPassword`, `verifyPassword` — swappable implementations
  (SQL user DB first, LDAP-capable shape later).
* `crypto/CryptoProvider.hpp` — `sha256(data)`, `hmacSha256(key, data)`,
  `pbkdf2(...)`, `randomBytes(n)`, `base64`, `constantTimeEquals`.

## Use cases (`src/core/usecases/`)

* `AccessService` — the *Access API implementation*. All operations take an
  `AuthContext{userId, isAdmin}` and enforce authorization:
  * volume: create, drop, list, info, uid
  * item: put/get (content via Storage), list, meta get/set, tags, query
    (find), trash (rm/undelete/purge), copy, duplicates, histogram, fsck
    (data/metadata/hash passes), statfs
  * full-text indexing of text content (simple tokenizer) on put/update
* `AuthService` — register/login/verify against `Authenticator` +
  `UserRepository`; session creation via `SessionRepository`.
* `QueryEngine` — MQL subset evaluation (`Query::matches(item)`), plus smart
  value parsing used by the CLI (`parseSmartValue`).
* `FullTextIndex` — tokenization and index maintenance through the FTS port.

## Interface adapters

* `LocalAccessApi` — in-process implementation of `IAccessApi` used by CLI and
  FUSE: wires concrete adapters (SqliteDatabase, LocalStorage, OpenSslCrypto)
  into the use cases.
* `RemoteAccessApi` (client) + `metafs-server` (server) — the same `IAccessApi`
  surface serialized as JSON over a length-prefixed TCP protocol; the server
  constructs `AccessService` exactly like the local path.
* `metafs-web` — HTTP server translating REST requests (upstream REST API
  shape) into `IAccessApi` calls; JWT auth.
* FUSE adapter — translates FUSE3 callbacks to `IAccessApi`.

## The single Access API surface

`IAccessApi` (in `src/accessapi/`) is the one contract shared by the C++
library users, CLI, FUSE, network client and web server:

```cpp
class IAccessApi {
public:
  virtual ~IAccessApi() = default;
  virtual Json      volumes_list() = 0;
  virtual Json      volume_create(std::string name) = 0;
  virtual bool      volume_drop(const std::string& name) = 0;
  virtual Json      volume_info(const std::string& name) = 0;

  virtual std::string item_put(const std::string& vol, std::string name,
                               const std::string& parent,
                               const std::string& src_path) = 0;
  virtual bool      item_get(const std::string& vol, const std::string& uid,
                             const std::string& dst_path) = 0;
  virtual Json      item_meta(const std::string& vol, const std::string& uid) = 0;
  virtual bool      item_meta_set(const std::string& vol,
                                  const std::string& uid,
                                  const Json& patch, bool remove_keys) = 0;
  virtual Json      item_list(const std::string& vol, const std::string& parent) = 0;
  virtual Json      item_find(const std::string& vol, const Json& query,
                              const Json& sort, int skip, int limit) = 0;
  virtual bool      item_rm(const std::string& vol, const std::string& uid) = 0;
  virtual bool      item_undelete(const std::string& vol, const std::string& uid) = 0;
  virtual bool      item_purge(const std::string& vol, const std::string& uid) = 0;
  virtual Json      item_trash(const std::string& vol) = 0;
  virtual bool      item_copy(const std::string& vol, const std::string& uid,
                              const std::string& new_name) = 0;
  virtual Json      item_duplicates(const std::string& vol) = 0;
  virtual Json      item_histogram(const std::string& vol,
                                   const std::string& key,
                                   const std::string& range) = 0;
  virtual Json      fsck(const std::string& vol, const std::string& passes) = 0;
  virtual Json      fsinfo(const std::string& vol) = 0;
  virtual Json      statfs(const std::string& vol) = 0;
  // auth (network mode; local mode uses ambient auth context)
  virtual Json      auth_register(const std::string& user,
                                  const std::string& secret) = 0;
  virtual Json      auth_login(const std::string& user,
                               const std::string& secret) = 0;
  virtual bool      auth_logout(const std::string& token) = 0;
  virtual Json      auth_verify(const std::string& token) = 0;
};
```

* `LocalAccessApi` implements it directly against `AccessService` with an
  ambient `AuthContext` (local mode: the SQL/storage access dictates user
  access — the current effective OS user is the user).
* `RemoteAccessApi` implements it over the network protocol with a session
  token; the server checks the session on each call.

## Database schema (shared by SQLite/PostgreSQL/MariaDB)

```sql
CREATE TABLE volumes (
  name     TEXT PRIMARY KEY,
  uid      TEXT NOT NULL,
  ctime    REAL NOT NULL,
  owner_id INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE items (
  uid     TEXT PRIMARY KEY,        -- SHA-256 hex of content (or folder UUID)
  vol     TEXT NOT NULL,
  meta    TEXT NOT NULL,           -- JSON metadata (per Handbook fundamentals)
  deleted INTEGER NOT NULL DEFAULT 0,
  UNIQUE (vol, uid)
);
CREATE INDEX items_vol ON items (vol);

CREATE TABLE fts (
  word TEXT NOT NULL,
  uid  TEXT NOT NULL,
  vol  TEXT NOT NULL,
  PRIMARY KEY (word, uid, vol)
);

CREATE TABLE users (
  id       INTEGER PRIMARY KEY AUTOINCREMENT,
  username TEXT NOT NULL UNIQUE,
  salt     BLOB NOT NULL,
  hash     BLOB NOT NULL,          -- PBKDF2-HMAC-SHA256
  admin    INTEGER NOT NULL DEFAULT 0,
  enabled  INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE sessions (
  token      TEXT PRIMARY KEY,
  user_id    INTEGER NOT NULL,
  created_at REAL NOT NULL,
  expires_at REAL NOT NULL
);
```

JSON columns make the *fully indexable, free-definable metadata* requirement
achievable portably across all three SQL backends; per-key indexes are added
by adapters where the backend supports them (e.g. SQLite `json_extract`
indexes, PostgreSQL GIN).

## Storage layout (local adapter)

Content-addressed storage, per upstream REST spec shape:

```
/var/lib/metafs/volumes/<volume>/
    data/20/91/<hash>      -- content objects, sharded by first bytes of hash
    metafs.db              -- SQLite metadata (other SQLs: external DSN)
```

Hash sharding mirrors the upstream content URLs (`/files/20/91/<uid>`).
Deduplication falls out naturally: identical content = identical hash = one
stored object (and `item_duplicates` finds them via the `hash` key).

## Project layout

```
CMakeLists.txt
cmake/            — Find modules / options
docs/             — spec/ + plans/ (this documentation)
src/
  core/           — entities, use cases, ports (vendor-free)
  accessapi/      — IAccessApi + Local/Remote implementations (interface layer)
  adapters/       — sqlitedb, pgdb, mariadbdb, localstorage, s3storage,
                    opensslcrypto, fuse, rpc (client+server), web, cli
  bin/            — executable mains: mfs, metafs-server, metafs-fuse, metafs-web
tests/            — unit tests per module (CTest)
```
