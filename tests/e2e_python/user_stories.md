# MetaFS User Stories for E2E Testing

## File Operations

### US-1: Add a file via CLI
As a user, I want to add a file to a volume using the CLI so that I can store my documents.
- **Acceptance**: File is stored, can be listed, metadata is preserved

### US-2: Modify a file via CLI
As a user, I want to update an existing file so that I can change its content.
- **Acceptance**: Old version goes to trash, new version is active, both can be recovered

### US-3: Delete a file via CLI
As a user, I want to delete a file so that it's moved to trash.
- **Acceptance**: File disappears from listing, appears in trash, can be undeleted

### US-4: Permanently delete a file
As a user, I want to permanently delete a file so that it cannot be recovered.
- **Acceptance**: File is purged, not in trash, storage is freed

### US-5: Add a file via FUSE
As a user, I want to add a file by copying it to a FUSE mount so that I can use standard file operations.
- **Acceptance**: File appears in MetaFS, can be read back

### US-6: Modify a file via FUSE
As a user, I want to edit a file through the FUSE mount so that changes are saved.
- **Acceptance**: File content is updated, version is tracked

### US-7: Delete a file via FUSE
As a user, I want to delete a file through the FUSE mount so that it's moved to trash.
- **Acceptance**: File is in trash, can be undeleted via CLI

## Folder Operations

### US-8: Create nested folders
As a user, I want to create a hierarchy of folders so that I can organize my files.
- **Acceptance**: All folders exist, can navigate hierarchy

### US-9: Move files between folders
As a user, I want to move files between folders so that I can reorganize.
- **Acceptance**: File is in new folder, not in old folder

### US-10: Delete folder with contents
As a user, I want to delete a folder with files so that everything is moved to trash.
- **Acceptance**: Folder and all contents in trash

## Metadata Operations

### US-11: Set custom metadata
As a user, I want to add custom metadata to files so that I can categorize and search them.
- **Acceptance**: Metadata is stored, can be queried

### US-12: Search by metadata
As a user, I want to find files by their metadata so that I can quickly locate what I need.
- **Acceptance**: Correct files are returned

## Edge Cases

### US-13: Handle duplicate filenames
As a user, I want the system to handle duplicate filenames gracefully so that I don't lose data.
- **Acceptance**: Old file moved to trash, new file stored

### US-14: Handle special characters in filenames
As a user, I want to use filenames with spaces and special characters so that I can organize naturally.
- **Acceptance**: Files created, listed, and retrieved correctly

### US-15: Handle large files
As a user, I want to store large files (1MB+) so that the system is production-ready.
- **Acceptance**: File stored and retrieved without corruption

### US-16: Handle concurrent operations
As a user, I want to perform multiple operations quickly so that the system is responsive.
- **Acceptance**: Operations complete successfully, data integrity maintained

## Maintenance

### US-17: Run fsck
As a user, I want to verify filesystem integrity so that I can detect corruption.
- **Acceptance**: fsck runs, reports no errors for valid data

### US-18: View volume information
As a user, I want to see volume statistics so that I can monitor usage.
- **Acceptance**: Volume info shows correct item count and sizes

---

# Persona Stories (US-19 and up)

These stories are written from personas and are the input for the alpha
feature set and the next round of e2e tests. Each story carries an
**Alignment** verdict against the current implementation:

- **Supported** — works today end to end
- **Partial** — works with a limitation worth knowing
- **Gap** — not implemented; candidate for the pre-alpha feature set

## P1 — The Project Juggler

Runs several projects in parallel: a house renovation, a school thesis,
and a friend group's summer party. The party playlist lives in MetaFS, as
does all project data. Projects are tagged; PDFs/EPUBs live in one
reference-material location but tags should bring them "into" the project.

### US-19: Tag items into projects
As a project juggler, I want to tag every item with the project it belongs
to (`proj/renovation`, `proj/thesis`, `proj/party`) so that one physical
copy can serve several projects.
- **Acceptance**: `mfs tag +proj/thesis <uid>` works; `mfs find tag:proj/thesis`
  returns exactly the tagged items across all folders.
- **Alignment**: Supported — tags are stored verbatim and searchable by
  exact match. No hierarchy semantics: `find tag:proj` does not roll up
  `proj/thesis` (equality only in `termsToQuery`).

### US-20: Reference material shared across projects
As a project juggler, I want my reference PDFs/EPUBs stored once in a
reference-material location, with each document visible in the projects
that reference it, without copying files around.
- **Acceptance**: A document lives in one folder; per project I can get a
  listing of "everything belonging to this project" including the shared
  reference documents.
- **Alignment**: Supported (all interfaces) — tag views
  (`docs/plans/tag-views.md`): every tagged item is visible under
  `/.tags/<tag>/<name>` (hierarchical tags nest), and a `.tagviews.json`
  volume-root item maps tags to arbitrary paths
  (`{"proj/thesis": "Projects/Thesis"}`) so tagged items appear there as
  well. FUSE mounts materialize the views as directories; the CLI
  resolves the same paths in `mfs ls` (`.tags/...`, view paths, real
  paths, and the `.tags` entry in the root listing); the web server
  exposes them as `GET /{vol}/tags/{tag...}` and
  `GET /{vol}/tree/{path...}`. All three share one resolver
  (`src/accessapi/TagViews`). Virtual entries are read-only;
  colliding names use the explicit `<name>~<uid>` form.

### US-21: Import an existing directory tree once
As a project juggler, I want to import my existing reference-material
directory tree into the volume, preserving modification times.
- **Acceptance**: `mfs put -r <dir> --parent <uid>` imports the tree;
  mtimes match the source.
- **Alignment**: Supported — `put -r` (mtime preserved).

### US-22: Keep a working directory in sync
As a project juggler, I want my ongoing working directory (thesis drafts,
renovation spreadsheets) delta-synced into the volume so that only changed
files are re-stored.
- **Acceptance**: `mfs sync -r <dir>` after an edit re-uploads only the
  changed file; a second run with no changes is a no-op.
- **Alignment**: Supported — `sync -r` with optional `--delete`.

### US-23: Full-text search over reference documents
As a project juggler, I want to search the content of my PDFs and EPUBs,
not just their names, so that "which paper mentioned vapor barriers?"
has an answer.
- **Acceptance**: `mfs find fts:vapor` matches text inside a stored PDF
  or EPUB.
- **Alignment**: Supported — built-in text providers: `pdftotext` for
  PDFs and `unzip` + in-process tag stripping for EPUBs, registered
  automatically when the commands are installed
  (`METAFS_PDFTOTEXT` / `METAFS_UNZIP` override; the admin
  `METAFS_TEXT_CMD` provider still wins for its mimes).

### US-24: Party playlist as stored files
As a project juggler, I want the party playlist songs stored in the volume
with their ID3 metadata so that I can find "the 90s songs" without opening
an audio player.
- **Acceptance**: `mfs put song.mp3` extracts title/artist/album/genre/year;
  `mfs find genre:Pop` returns the song.
- **Alignment**: Supported — MP3 (ID3 text frames, `audio.duration`
  exact for Xing/Info VBR, CBR estimate otherwise), WAV, FLAC
  (STREAMINFO duration + Vorbis comments), Ogg Vorbis/Opus (duration +
  tags) and M4A/MP4 (mvhd duration); `mfind 'audio.duration:5..8min'`
  works across all of them.

### US-25: Recover an accidental overwrite
As a project juggler, I want to get yesterday's version of my thesis draft
back after I overwrote it.
- **Acceptance**: `mfs versions <uid>` lists the chain; the older version
  is recoverable (it went to trash, not into the void).
- **Alignment**: Supported — version chain + trash + undelete.

## P2 — The PhD Researcher

Manages dozens of papers, wants metadata-first organization with
citation export into Zotero, and hates duplicate PDFs.

### US-26: Capture citation metadata from a DOI
As a researcher, I want to store a paper and resolve its bibliographic
metadata from a DOI/arXiv ID/ISBN so that I don't type citations by hand.
- **Acceptance**: `mfs cite <uid> 10.1000/x` fills `citation.*` metadata.
- **Alignment**: Supported — `cite` (DOI/arXiv/ISBN resolution).

### US-27: Export to Zotero
As a researcher, I want to export a paper's citation as BibTeX so it
imports straight into Zotero.
- **Acceptance**: `mfs export <uid> --format bibtex` produces valid
  BibTeX; also `--format csl` (CSL JSON).
- **Alignment**: Supported — `export` (Milestone 7 item, done).

### US-28: Mark related papers
As a researcher, I want to link papers that cite each other so that
finding one surfaces the other.
- **Acceptance**: `mfs relate <uidA> <uidB>`; `mfs related <uidA>` lists B
  and `mfs related <uidB>` lists A (symmetric).
- **Alignment**: Supported — `relate`/`unrelate`/`related`.

### US-29: Reusable literature searches
As a researcher, I want to save "survey papers from 2021 tagged
method/survey" so that I can re-run it as the library grows.
- **Acceptance**: `mfs search save surveys 'tag:method/survey year:2021'`;
  `mfs search run surveys` re-executes and returns current results.
- **Alignment**: Supported — saved searches (`search save/rm/list/run`).

### US-30: No duplicate PDFs
As a researcher, I want to know when I import a paper I already have,
even under a different filename.
- **Acceptance**: `mfs dup` lists content-identical items regardless of
  name or location.
- **Alignment**: Supported — `dup` (SHA-256 content hash).

## P3 — The Event Photographer

Comes home from a shoot with hundreds of JPEGs and wants the camera's
metadata to do the organizing.

### US-31: Bulk import with EXIF
As a photographer, I want image dimensions and EXIF data extracted on
import so that my photos are queryable without manual tagging.
- **Acceptance**: `mfs put photo.jpg` sets `image.width`, `image.height`;
  `mfs find 'image.pixels:5M..10M'` returns matching photos.
- **Alignment**: Supported — built-in image extractor for JPEG/PNG/GIF/
  WebP, including EXIF.

### US-32: Find photos by place
As a photographer, I want all photos taken near a city so that I can pull
the shoot location set quickly.
- **Acceptance**: `mfs find location:Berlin` or
  `mfind location:city=Denver,dist=130mi` returns geotagged photos within
  range.
- **Alignment**: Supported — Geonames lookup + `$near` queries. Depends on
  the Geonames data being configured (adapter dependency).

### US-33: Thumbnails for contact sheets
As a photographer, I want thumbnails generated so that a web UI or file
manager can show previews.
- **Acceptance**: `mfs thumb <uid> out.png` produces a PNG;
  `mfs thumb --regenerate --all` rebuilds the set.
- **Alignment**: Supported — thumbnail adapter + `thumb` command.

### US-34: Histograms over camera metadata
As a photographer, I want a histogram of, say, focal lengths so that I can
see what gear I actually use.
- **Acceptance**: `mfs hist <key>` buckets the values of any captured
  metadata key.
- **Alignment**: Supported — `hist` over any extracted key.

## P4 — The Party DJ (P1's playlist, taken seriously)

Curates playlists and cares about durations, duplicates, and ordering.

### US-35: Find songs by mood, drop duplicates
As a DJ, I want all songs tagged `party` and any double-imported copy
flagged so the playlist stays clean.
- **Acceptance**: `mfs find tag:party` plus `mfs dup` identifies repeats;
  the repeats can be removed.
- **Alignment**: Supported — tags + `dup`.

### US-36: An ordered playlist
As a DJ, I want the party playlist to have a playing order, not just a
tagged set.
- **Acceptance**: The playlist has a defined sequence retrievable in that
  order.
- **Alignment**: Supported — ordered collections: any item with a `list`
  key is a collection; `mfs collect <uid> <uid>...` appends in order,
  `mfs collection <uid>` lists the members in order. The `list` key is
  queryable (membership via array containment).

### US-37: Playlist duration sanity check
As a DJ, I want the total playing time of the playlist so that I know the
party set is long enough.
- **Acceptance**: A query/aggregation over `audio.duration` sums the set.
- **Alignment**: Supported — `audio.duration` is extracted (US-24) and
  `mfs collection <uid>` prints the total playing time of the members
  that carry it.

## P5 — The Family Archivist

Digitizes scans, letters, and photos; wants durable, verifiable storage
with people-tagged metadata.

### US-38: People tagging on scans
As a family archivist, I want to tag scanned documents with the people
they concern (`person/grandma`, `person/uncle-tom`) so the family tree is
searchable.
- **Acceptance**: `mfs tag +person/grandma <uid>`; multi-value person
  lists via `meta --person[]=grandma,uncle-tom`; both searchable.
- **Alignment**: Supported — tags + array metadata.

### US-39: Portable offline backup
As a family archivist, I want to export a whole project (files plus
metadata) into a single portable archive so that it survives even if
MetaFS doesn't.
- **Acceptance**: `mfs marc cz family.marc <uid>...` creates a compressed
  archive with metadata; `marc x` restores items with metadata intact.
- **Alignment**: Supported — `marc c|a|t|x`; the +z modifier wraps the
  archive in a zlib stream (MARCZ magic) via the optional zlib adapter,
  detected transparently on toc/extract. Without zlib compiled in,
  +z and compressed archives report a clear error instead of failing
  obscurely.

### US-40: Integrity check after restore
As a family archivist, I want to verify the restored volume so that I
trust the backup before deleting the originals.
- **Acceptance**: `mfs fsck hash` re-hashes content and reports no errors.
- **Alignment**: Supported — `fsck [data|metadata|hash|orphan]`.

### US-41: Search inside scanned letters (OCR)
As a family archivist, I want to full-text-search scanned documents so
that "the letter mentioning the farm" is findable.
- **Acceptance**: `mfs find fts:farm` matches text inside a scanned PDF.
- **Alignment**: **Gap** — same root cause as US-23 (no PDF text
  extraction; OCR would additionally need a `pdftotext`-style adapter with
  OCR pre-processing). Realistically out of alpha scope; US-23 is the
  cheaper subset.

## P6 — The Frequent Traveler

Keeps a journal and photos from trips; wants place and time to be
first-class.

### US-42: Geo-tag by city name
As a traveler, I want to tag journal entries and photos with a city so
that "everything from the Lisbon trip" is one query.
- **Acceptance**: `mfs meta --location.city=Lisbon <uid>` resolves
  coordinates; `mfs find location:Lisbon` returns the set.
- **Alignment**: Supported — city-name geo resolution.

### US-43: Region queries
As a traveler, I want all items within 200 km of Vienna so that a road
trip's artifacts group together.
- **Acceptance**: `mfs find location:city=Vienna,dist=200km` returns items
  within range.
- **Alignment**: Supported — `$near` with `dist`.

### US-44: Trip timeline
As a traveler, I want a timeline of when items were created so that I can
reconstruct the trip chronologically.
- **Acceptance**: `mfs hist otime` (or an `agg` on `otime`) buckets items
  by date; sort by `otime` orders the trip.
- **Alignment**: Supported — `hist`/`agg` over time keys.

## P7 — The Backup-Conscious Freelancer

Two machines, client data, and a healthy fear of data loss.

### US-45: Two-machine delta sync
As a freelancer, I want my laptop and desktop both syncing into the
volume so that whichever machine I used, the work is stored.
- **Acceptance**: `mfs sync -r` from either machine converges; unchanged
  files are skipped on both sides.
- **Alignment**: Supported — `sync -r` (single volume, last-writer-wins;
  no conflict reporting yet — the `--report-conflicts` mode is deferred in
  Milestone 7).

### US-46: Deduplicate across clients
As a freelancer, I want the same client PDF imported from both machines
detected as one item so that I don't store it twice.
- **Acceptance**: `mfs dup` lists the cross-client copy.
- **Alignment**: Supported — content-addressed storage + `dup`.

### US-47: Verify after a crash
As a freelancer, I want to check the volume after an unplanned shutdown
so that I know whether anything was damaged.
- **Acceptance**: `mfs fsck` reports clean (or names the orphans).
- **Alignment**: Supported — `fsck` incl. `orphan` mode.

### US-48: Know my footprint
As a freelancer, I want to see how much I've stored so that I can plan
backups.
- **Acceptance**: `mfs fsinfo` shows item count and sizes; `mfs quota`
  shows usage.
- **Alignment**: Supported — `fsinfo` + `quota` (quota limits matter more
  post-alpha when multiple users exist).

---

# Item identity model note

The item uid is decoupled from the content hash (see
`docs/plans/milestones.md`): identical content may exist as separate
items, `dup` flags them, and re-imports no longer move the original or
drop its metadata. Same-name re-puts of identical content refresh the
item in place. This is the model the duplicate-detection stories
(US-30, US-35, US-46) were written against.

# Needs vs. Implementation — Alignment Analysis

| Persona need | Status | Where / notes |
|---|---|---|
| Plain + hierarchical tags (`proj/thesis`) | Supported | `tag`/`find tag:` — exact match only, no prefix roll-up |
| Tag-defined virtual project directories | Supported (FUSE) | `/.tags/<tag>/` tree + `.tagviews.json` view paths (see `docs/plans/tag-views.md`); CLI/web follow-up |
| Recursive import, mtime preserved | Supported | `put -r` |
| Delta sync incl. remote deletion | Supported | `sync -r [--delete]`; conflict reporting deferred |
| Full-text search (text/HTML/markdown) | Supported | `find fts:` + inverted index |
| Full-text search (PDF/EPUB/Office/ODF) | Supported | built-in pdftotext + unzip text providers (docx/xlsx/pptx/odt/ods/odp), zero-config |
| Audio metadata + duration | Supported | MP3, WAV, FLAC, Ogg Vorbis/Opus, M4A/MP4 extractors |
| Ordered collections (playlists) | Supported | `list` key + `collect`/`uncollect`/`collection` (CLI, RPC, Access API) |
| Citations: DOI/arXiv/ISBN resolve, BibTeX/CSL export | Supported | `cite`, `export` |
| Related items (symmetric) | Supported | `relate`/`related` |
| Saved searches | Supported | `search save/run` (CLI only) |
| Duplicate detection (content hash) | Supported | `dup` |
| Version chains, trash, undelete | Supported | `versions`, `trash`, `undelete` |
| EXIF extraction, image queries, thumbnails | Supported | built-in extractors, `thumb` |
| Geo: city lookup, radius queries | Supported | Geonames adapter; needs geo data configured |
| Histograms / aggregations | Supported | `hist`, `agg` |
| Portable archive backup (metadata incl.) | Supported | `marc` |
| Integrity checking | Supported | `fsck data|metadata|hash|orphan` |
| Web UI | Partial | Shell only at `/ui` (recent `ac3e28b`); not persona-usable yet |
| Single-user local mode | Supported | `LocalAccessApi` with `authEnabled=false`; auth/grants are network-mode features |

## Gaps that block the personas (pre-alpha candidates, in priority order)

1. ~~**Tag views as directories (US-20).**~~ **Done** — FUSE tag views
   (`.tags` tree + `.tagviews.json`), see `docs/plans/tag-views.md`.
   A pre-existing daemonized-mount staleness bug was fixed with it
   (SQLite connection across libfuse's `fork()`): the Access API is now
   created lazily in the forked child.
2. ~~**PDF/EPUB text extraction (US-23, US-41).**~~ **Done** — built-in
   pdftotext/unzip text providers (US-41's OCR remains available via the
   admin `METAFS_TEXT_CMD` provider).
3. ~~**`audio.duration` extraction (US-24, US-37).**~~ **Done** — MP3
   frame-header parsing with Xing/Info VBR support.
4. ~~**Ordered collections (US-36).**~~ **Done** — the `list` metadata
   key with `collect`/`uncollect`/`collection` on the CLI, RPC and
   Access API; `mfs collection` sums `audio.duration` when present
   (US-37).

## E2E testing plan toward alpha

Existing suites (`tests/e2e_python/`) cover CLI, FUSE, metadata, network,
web, and Postgres operations mechanically. The persona stories above call
for workflow-level e2e tests that exercise features in combination, in
the single-user local model (no network auth):

| Suite | Stories | Status |
|---|---|---|
| `test_project_workflow.py` | US-19, 20, 21, 22, 25 + the fork/WAL daemonized-mount regression | done |
| `test_reference_library.py` | US-23 + saved-search project views | done (needs pdftotext/unzip installed; skips otherwise) |
| `test_playlist_workflow.py` | US-24, 35, 36, 37 | done |
| `test_research_workflow.py` | US-26..30 | done (citation resolution runs against a stub command, no network needed) |
| `test_photo_geo_workflow.py` | US-31..34, 42..44 | done (Geonames fallback table; a cities500 dump only extends coverage) |
| `test_backup_recovery.py` | US-39, 40, 45..48 | done |

The alpha acceptance bar for each persona is: its workflow suite passing
in a single volume with `authEnabled=false`. All seven workflow suites
are written and green — the alpha e2e bar is met.
