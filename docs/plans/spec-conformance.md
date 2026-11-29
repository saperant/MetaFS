# Spec Conformance: checking the implementation against metafs.org

`docs/spec/` is the extracted MetaFS specification (source of truth, extracted
from <https://metafs.org>, CC BY-SA 3.0). This document describes how we check
that the C++ implementation in `src/` matches it. The living traceability
matrix is `scripts/check_spec_conformance.py`; this file records the method,
the classification policy, and the current status.

## Method

1. **Validate the extraction.** `docs/spec/README.md` maps each local page to
   its metafs.org URL. Spot-check the local pages against the upstream pages;
   drift there is a spec-fidelity issue, fixed in the extraction, not in code.
2. **Automatable sweep.** `scripts/check_spec_conformance.py` encodes the
   automatable spec requirements as a data-driven table (`REQUIREMENTS`):
   CLI subcommands vs. the dispatch in `src/adapters/cli/Cli.cpp` (plus
   `mfs help` output when a binary is available), mfind query syntax and smart
   values vs. `src/adapters/cli/SmartValues.cpp`, MQL operators vs.
   `src/core/entities/Query.cpp`, aggregation stages/accumulators vs.
   `src/core/usecases/AccessService.cpp`, REST routes vs.
   `src/adapters/web/WebServer.cpp`, system keys, volume-name rules,
   semantic feeds, and best-practice metadata keys.

   Run it:

   ```sh
   python3 scripts/check_spec_conformance.py            # report
   python3 scripts/check_spec_conformance.py --strict \  # gate (see below)
       [--binary build/src/mfs]
   ```

   Each row has a recorded *expectation* (`pass` or `gap`). `--strict` exits
   non-zero when an actual status differs from the expectation — i.e. a new
   regression, or a gap that got implemented and the expectation was not
   flipped. CI runs it with `--strict` against the freshly built binary.
3. **Spec-example replay (manual).** The concrete examples in
   `docs/spec/handbook.md` §3.1.2 and `docs/spec/quickstart.md` are run
   verbatim against a fresh temp volume (`METAFS_ROOT`/`METAFS_DB` under
   `/tmp`) and the resulting metadata/query results compared with the spec
   text. The persona workflows in `tests/e2e_python/` cover the same ground
   end-to-end.
4. **Unit/e2e tests.** Every spec'd behavior that is implemented should have
   a test in `tests/` (CTest) or `tests/e2e_python/`; per `AGENTS.md`, new
   core behavior lands with a test.

## Classification policy

Every finding is exactly one of:

- **pass** — implemented and checked.
- **gap** — specified but not built; recorded with `expect="gap"` and a note
  pointing at the backlog (`docs/plans/milestones.md`, `docs/personas.md`
  `[spec]` tags). Implementing it flips the expectation to `pass`.
- **deviation** — intentional difference from upstream, documented with a
  justification referencing the spec text (model: the uid ≠ content-hash
  change in `docs/plans/milestones.md`; REST API is "preliminary" upstream;
  MetaFS::Cloud is out of scope).
- **spec-extraction error** — local `docs/spec/` does not match metafs.org;
  fix the extraction.

Normative reading order for conflicts: `handbook.md` and `quickreference.md`
are normative for behavior; `rest-api.md` is explicitly preliminary;
`cloud.md` is out of scope.

## Current status

Latest sweep: **65 requirements, 57 pass, 8 gap, 0 expectation mismatches**
(run `python3 scripts/check_spec_conformance.py --strict` for the live table).

Known gaps (all recorded in the script with `expect="gap"`):

- `S04` — storage units ZB/YB (1024^7, 1024^8) missing from the smart-value
  table in `SmartValues.cpp` (KB..EB are present).
- `A03` — not all programming.md expression operators (`$cmp`, `$abs`, …)
  are implemented in the aggregation engine.
- `R04` — `$distinct` on array keys in REST `find` (rest-api.md §3.1).
- `E02`–`E06` — semantic feeds entities / timings / quantities / sentiments /
  topics (semantics.md §2.1; only locations are implemented).

Documented deviations:

- `V01` — volume names: the spec maps invalid characters to lowercase /
  truncates; the implementation lowercases and then *rejects* names outside
  `[a-z0-9_-]` (`validVolumeName` in `AccessService.cpp`).
- Item uid is a fresh per-item identity, not the content hash (see
  "Item identity model" in `docs/plans/milestones.md`).

Out of scope (per `docs/plans/milestones.md`): Elasticsearch/MongoDB
backends, MariaDB adapter, LDAP authenticator, MetaFS::Cloud services.

## Extending the sweep

Add a row to `REQUIREMENTS` in `scripts/check_spec_conformance.py` for every
new automatable spec requirement (kinds: `file`, `dir`, `cli`, `exists`).
Non-automatable requirements (e.g. exact output formatting, FUSE mount
behavior) are covered by the e2e suites and manual spec-example replay
instead.
