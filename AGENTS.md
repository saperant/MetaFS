# AGENTS.md

Guidance for coding agents (human and AI) working on MetaFS.

## Project

MetaFS is a C++17 implementation of the [MetaFS specification](https://metafs.org)
for Linux: a metadata-focused filesystem with JSON metadata per item,
content-addressed data storage, MQL-style search, full-text search, trash,
and fsck. Clean Architecture (Bob Martin) throughout.

## Documentation map

Read these before making non-trivial changes:

- `docs/spec/` — the extracted MetaFS specification (source of truth for
  behavior, CLI commands, smart values, semantics, REST API). Start with
  `docs/spec/README.md` for the page index.
- `docs/plans/milestones.md` — milestone plan and current status.
- `docs/plans/architecture.md` — the Clean Architecture layering, the Access
  API contract, and the shared SQL schema.
- `docs/plans/security.md` — the security plan: assets, threats, auth model
  per mode, and what is intentionally deferred.
- `README.md` — build instructions, tool overview, and licensing.

## Working principles

- **Sleek and fast.** Prefer small, focused code over frameworks and
  abstraction layers we do not need yet. The filesystem must stay quick:
  avoid needless copies, allocations, and blocking I/O on hot paths. Every
  dependency must earn its place.
- **Standard libraries first.** Use the C++17 standard library, POSIX, and
  the dependencies we already have (SQLite3, OpenSSL, FUSE3, libpq,
  libmariadb) before reaching for anything new. Adding a new dependency
  requires a concrete justification, not convenience.
- **C++ is the main language.** C is fine where a C library interface
  demands it (e.g. FUSE, OpenSSL). Any other language needs a good,
  explicit reason.
- **Tests are not optional.** Core functionality should be fully tested —
  the goal is 100% coverage of `src/core` behavior. Even when not doing
  strict TDD, write tests alongside the code: no new core behavior lands
  without a test that exercises it, and every bug fix gets a regression
  test first.

## Architecture rules

- `src/core` is vendor-free: entities, ports (interfaces), and use cases
  only. No SQLite, OpenSSL, FUSE, socket, or other vendor code here.
- Adapters in `src/adapters` implement the ports. New databases
  (PostgreSQL, MariaDB), storage backends (S3), and authenticators (LDAP)
  plug in here — never by editing the core.
- `src/accessapi` is the single API that the C++ library, CLI, FUSE,
  network client/server, and web server all go through. Do not bypass it.
- Security-relevant changes (auth, tokens, hashing, validation) must be
  checked against `docs/plans/security.md`.

## Build and test

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

- Tests live in `tests/` (framework: `tests/TestMain.hpp`); they use temp
  dirs under `/tmp` and need no network or privileges.
- Builds must be warning-clean under `-Wall -Wextra -Wpedantic -Wshadow
  -Wconversion -Wsign-conversion` (see `cmake/Warnings.cmake`).
- CI (`.github/workflows/ci.yml`) runs the unit tests in Debug and Release
  on every push and pull request to `main`. Keep it green.
- Environment knobs: `METAFS_ROOT` (storage root), `METAFS_DB` (SQLite
  path).

## Conventions

- Commits: short imperative subject lines.
- Trunk-based development: commit directly to `main`. Do not create
  feature branches; keep commits small and always leave `main` green
  (build + `ctest` pass before you push).
- Don't check in build artifacts or databases (see `.gitignore`).
- Packaging is intentionally deferred — don't add it.
