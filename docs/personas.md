# MetaFS Personas & Use-Case Analysis

How different kinds of users would actually store data in MetaFS, where the
design beats the alternatives, and where the current implementation falls
short of what these users need. Status tags distinguish what is **implemented
today** in this C++ codebase from what the upstream spec
(`docs/spec/`) defines but is **not built yet** (see `docs/plans/milestones.md`,
"Out of scope").

Status legend:

* **[now]** — implemented in this repository and usable today
* **[spec]** — specified upstream (`docs/spec/`), planned, not implemented
* **[gap]** — neither specified nor planned; recommendation of this analysis

## Capability baseline (what personas can rely on)

Implemented today **[now]**:

* Volumes with content-addressed SHA-256 storage, JSON metadata per item,
  SQLite/PostgreSQL/MariaDB metadata, local or S3 data backend
* Full CLI (`mfs`): volumes, ls, find (smart values: storage sizes `10MB`,
  large numbers `5M`, ranges `size:1MB..10MB`, regex `name:/x/i`, `fts:`;
  date ranges like `ctime:2024/09..2024/12` — but *not* single dates,
  `~date`, or `2hr ago`, see Gaps #11), meta get/set, tags, put/get,
  trash/undelete/purge, cp, dup (duplicates), mkdir, fsck
  (data/metadata/hash), fsinfo, hist (histograms)
* FUSE mount: normal file tools work against a volume
* Network server + remote CLI; web REST server (`metafs-web`) with JWT auth,
  `GET /{volume}/items?{"find":{...},"sort":{...},"limit":n}` — **read-only**:
  no content streaming (`GET /{volume}/files/{uid}` returns 501) and no
  write/upload routes; writes go through CLI/FUSE/RPC
* MQL query subset (`$eq,$gt,$gte,$lt,$lte,$ne,$exists,$regex,$and,$or,$not,
  $nor`)
* Full-text search over **text MIME types only** (plain text, HTML, Markdown,
  CSS, XML, JSON)
* CLI `find` takes **one term** per invocation (`mfs find size>4GB`); AND of
  multiple conditions is expressed via the REST/RPC query object, not by
  passing several CLI terms
* Trash (rm → trash → undelete/purge), dedup via content hash, multi-user
  with PBKDF2 auth and **enforced** per-item `mode` bits

Specified but not implemented **[spec]**: full metadata-extraction coverage
(ODF, video, EXIF beyond dimensions), Geonames/location queries,
semantic feeds (entities, timings, topics), marc archives, trigger/plugin
system, aggregation pipeline, cloud analysis services.

## Persona 1 — The Data Hoarder ("4 TB of everything, nothing may be lost")

**Profile**: hundreds of thousands of files accumulated over 20 years —
ISOs, ripped media, downloads, mail archives, documents, "I might need it
someday". Organization attempts abandoned long ago; folder names like
`stuff/stuff2/new_final(3)`.

**How they store data in MetaFS**:

```sh
mfs --volume hoard volume create hoard        # one volume, no forced taxonomy
mfs --volume hoard put debian-12.5.0.iso
mfs --volume hoard find size>4GB
mfs --volume hoard hist mime                  # what do I actually have?
mfs --volume hoard dup                        # the 47 copies of that ISO
mfs --volume hoard fsck hash                  # is any of it rotting?
```

They stop pretending a tree can organize their data. The tree becomes one
view; retrieval is by query — by MIME histogram, size range, hash, tag, or
full text ("which file mentioned 'license key'?"). Content addressing means
re-importing the same ISO across three backup disks stores it **once** [now]
and `dup` proves it. `fsck hash` turns bit-rot from an invisible threat into
a reportable check [now].

**Why it beats the alternatives**:

| Alternative | Where it fails this persona |
|---|---|
| Plain filesystem | `find` by name only, no content queries, no dedup (4 TB is really 2.1 TB unique), corruption undetectable, renames orphan everything |
| Everything/Damselfly-style photo DAMs | media-only; ISOs and mail archives don't fit |
| Rsync to a NAS | replication without introspection: safe from disk death, blind to duplicates and rot |
| Git LFS | wrong tool: every change rewrites history, no metadata queries, terrible at binary blobs at this scale |

**Gaps for this persona**: bulk import of directory trees is file-by-file
(`put` takes one path) — ~~needs a recursive import [gap]~~ **fixed**:
`put -r` imports whole trees [now]; no `marc` archive
format yet for cold off-volume backups [spec]; duplicate *name* handling
trashes the old file [now] rather than ~~surfacing a merge prompt [gap]~~
**fixed**: `put` now surfaces the conflict — interactively it prompts
(replace / rename / skip / quit), and scripts get
`--on-conflict=replace|rename|skip`; `rename` stores a sibling
(`name (2).ext`), `skip` leaves the existing item untouched [now].

## Persona 2 — The Student ("My notes, slides, and essays per course")

**Profile**: semesters of lecture PDFs, notes, slides, assignment sheets,
each belonging to a course and a week. Currently: nested folders per
semester, duplicated PDFs across courses, no way to answer "show me
everything about Bayes' theorem" across all courses.

**How they store data in MetaFS**:

```sh
mfs --volume uni mkdir "Statistics 2024F"
mfs --volume uni put bayes-lecture.pdf --parent <folder-uid>
mfs --volume uni tag +stats <uid>
mfs --volume uni tag +week6 <uid>
mfs --volume uni meta --course=stats --week=6 <uid>
mfs --volume uni find course:stats
mfs --volume uni find fts:Bayes            # across every PDF's text [needs PDF handler, spec]
```

(Combining `course:stats` AND `week:6` in one query is expressed via the
REST/RPC query object — the CLI `find` takes one term per invocation.)

The killer feature is cross-cutting queries that folders can't express: the
same lecture tagged `exam-relevant`, found by topic via full text, or
`find 'mtime:14dy ago'` for "what did I touch this semester?" — where
smart *date ranges* work today (`ctime:2024/09..2024/12`) but relative
dates (`14dy ago`), single absolute dates, and `~date` do not yet parse
as dates in queries (see Gaps).
Nothing is lost to renaming: `week6/` becoming `week_06/` doesn't detach
tags or course metadata [now].

**Why it beats the alternatives**:

| Alternative | Where it fails |
|---|---|
| Folders + Spotlight/Windows Search | per-machine index, no portable tags, no typed queries (`size>10MB`, `ctime:~2024/10`), no trash safety net |
| Notion/Obsidian | content must live *inside* the app; PDFs stay outside, unsearched, untaggable |
| Zotero | built for references, not for slides, scratch code, and course admin PDFs (see Persona 3) |

**Gaps for this persona**: PDF text extraction isn't implemented, so `fts`
won't hit lecture PDFs until the PDF handler lands [spec]; no saved
searches/smart folders ("my week-6 view") [gap]. Thumbnails exist for
images [now] and, via the poster provider
(`METAFS_POSTER_CMD='application/pdf:pdftoppm -png -f 1 -l 1 -singlefile %f -'`),
for slide decks / PDF page previews [now].

## Persona 3 — The Researcher ("Papers, data, code, lab notebooks")

**Profile**: reads and annotates hundreds of papers, produces datasets and
figures, must cite precisely, revisits literature years later. Today they
run Zotero *plus* Mendeley *plus* a lab data server *plus* their head.

**How they store data in MetaFS**:

```sh
mfs --volume lab put smith2024-methods.pdf
mfs --volume lab meta --author="Smith, J." --year=2024 --doi=10.1234/abcd <uid>
mfs --volume lab tag +ml <uid>
mfs --volume lab tag +optimization <uid>
mfs --volume lab find author:/Smith/i
mfs --volume lab find year:2024
mfs --volume lab find fts:stochastic-gradient
```

MetaFS gives them one store for the *whole* research life: papers, raw
datasets, figure exports, ethics forms, and code — all queryable with the
same MQL, all with `otime` to record when a paper was actually written
(1848, not 2013 when it was PDF'd — via `meta --otime=1848` [spec'd; note
that absolute-date smart values are not yet parsed on the `meta` path
either — `--otime=1848` stores the bare number 1848 today, see Gaps]).

**Where MetaFS genuinely beats Zotero**:

| Dimension | Zotero | MetaFS |
|---|---|---|
| Scope | bibliographic items + attachments | any item: PDFs, CSVs, 40 GB HDF5, figures |
| Metadata | fixed schema + some custom fields | free-form JSON, fully indexed, dot-notation keys [now] |
| Queries | SQLite/API for plugins; UI filters | MQL across *all* items, from CLI, FUSE context, or REST [now] |
| Content search | full-text on attached PDFs via external engine | FTS on text content [now; PDF handler: spec] |
| Integrity | none | SHA-256 per item, `fsck hash` [now] |
| Data sets | poor fit (attachment-size strain) | first-class: size/smart-range queries, dedup |
| Multi-user | group libraries, coarse | per-item `mode` bits, enforced [now]; ACLs [spec] |
| Lock-in | SQLite + WebDAV storage, Zotero-specific API | JSON metadata in SQL + content-addressed store: trivially scriptable, no DB schema archaeology |

The honest framing: Zotero's citation rendering, BibTeX export, and "grab
metadata from arXiv" browser integration are genuinely better at the
*moment of acquisition*. MetaFS is the better *substrate for the following
decade*. The right architecture is Zotero as a front-end on top of MetaFS
storage — the REST API and free-form metadata make that feasible [now].

**Gaps for this persona**: no DOI/arXiv metadata fetch [gap]; PDF FTS and
annotation extraction need handlers [spec]; aggregation (`$group` count of
papers per topic) is specified but missing [spec].

## Persona 4 — The Developer ("Code, datasets, artifacts, AI models")

**Profile**: source in git, but everything *around* the code is homeless —
training datasets, model checkpoints, build artifacts, profiling logs,
design docs. `~/Downloads/model-final-final.bin`.

**How they store data in MetaFS**:

```sh
mfs --volume dev put train-2024-10.csv
mfs --volume dev meta --dataset=train --rows=1.2M <uid>
mfs --volume dev put resnet50-ckpt-epoch12.bin
mfs --volume dev meta --model=resnet50 --epoch=12 --val-acc=0.913 <uid>
mfs --volume dev find model:resnet50
mfs --volume dev find val-acc>0.9
mfs --volume dev dup                       # that checkpoint, uploaded twice
mfs --volume dev find mime:application/octet-stream
```

(Multi-condition ANDs like `model:resnet50` + `val-acc>0.9` are one
REST/RPC query object; the CLI `find` takes one term per invocation.)

Checkpoints and datasets are where content addressing pays: the same 500 MB
blob put twice costs 500 MB, not 1 GB [now]. Smart values make data queries
ergonomic (`rows:1M..2M`, `'size>1GB'`) [now]. Via FUSE they can just
`cp big-thing.vt/` into the volume from any tool [now], and the REST API
makes read access scriptable in CI (`curl metafs/…/items?{"find":
{"model":"resnet50","val-acc":{"$gt":0.9}}}`) [now] — though the web
layer is currently read-only (see Gaps).

Git comparison, honestly: git stays for source (it's a versioning tool,
MetaFS is not one). But git is a *disaster* for 500 MB binaries, and
`git lfs` is pointer bookkeeping with no queries. MetaFS doesn't compete; it
takes everything git cannot hold, and answers questions git never could.

**Gaps for this persona**: ~~no item-level version history browser —
`version` bumps on identical content, but there's no first-class "give me
the previous version" chain [gap]; no HTTP `PUT`/content upload (web
`files` route returns 501, REST is read-only) [now-gap]; no trigger
hooks ("re-index on dataset update") [spec]; no `mtime`-preserving
recursive sync (a `metafs-rsync`) [gap].~~ **fixed**: version chains are
browsable end-to-end (`mfs versions <uid>`, RPC `item.versions` — head,
prior/next links, cycle-safe [now]); the web layer accepts `PUT`/`POST`
content uploads incl. resumable `Content-Range` chunks [now]; trigger
hooks landed (`mfs trigger`, RPC `trigger.*` [now]); delta sync landed:
`mfs sync -r <dir> [--delete]` skips unchanged files (size+mtime),
re-uploads modified ones (version chain) and optionally mirrors source
deletions (subtrees to trash, recoverable) [now].

## Persona 5 — The CAD/Media Designer ("Assemblies, renders, sources")

**Profile**: Fusion/SolidWorks/Blender user with project trees where a
single logical model fans out into dozens of exports: `.step`, `.stl`,
renders, spec sheets, revision B of the bracket that must not be confused
with revision A.

**How they store data in MetaFS**:

```sh
mfs --volume projects mkdir "Bracket RevB"
mfs --volume projects put bracket-revb.step --parent <folder-uid>
mfs --volume projects meta --part=BRK-0042 --revision=B --material=AL6061 <uid>
mfs --volume projects tag +released <uid>
mfs --volume projects find part:BRK-0042
mfs --volume projects find revision!=A
mfs --volume projects find size>100MB
```

(The "released AND revision B" combination is one REST/RPC query object;
`mime:model/stl` requires the MIME to have been extracted or set
explicitly.)

This is where "no topological constraints" [spec, about.md] becomes
practical: the *same* item appears in the per-part view (`part:BRK-0042`) and
the per-client view (`tag:+acme`) without being copied — folders are one
view, queries are the others [now]. Dedup kills the accidental 14 identical
STL exports [now]. `dup` across a whole project finds the model exported
twice under different names [now].

**Gaps for this persona**: this is the persona *most* hurt by missing
handlers — no STEP/STL/render preview extraction [spec] (image
thumbnails landed [now], but CAD formats remain); histogram
over `part:` would be their primary inventory view (implemented for scalar
keys [now], but without extracted CAD metadata there's little to
histogram); no assembly/link graph (which STEP references which part) [gap].

## Persona 6 — The Family Archivist ("Just don't lose our photos — and find that tax form")

**Profile**: not IT-skilled, doesn't want to become IT-skilled. Thousands of
phone photos, scanned tax documents, birthday cards, the kids' drawings.
Their current "backup" is one external disk that lives in the same room as
the laptop.

**How they store data in MetaFS** — honestly, not via `mfs`. Their window
into MetaFS is FUSE [now] plus ~~eventually, a simple web UI [gap]~~
**fixed**: a single-page web UI is served at `GET /ui` [now] (login → browse
folders, search, gallery, upload, mkdir, trash — all over the existing
JWT-authenticated JSON API; thumbnails and previews authenticate via
`?token=`):

```sh
# once, set up by whoever helps them:
metafs-web --bind 127.0.0.1 --port 8080      # JWT-authenticated REST [now]
metafs-fuse family ~/Family                  # appears as a normal folder [now]
cp -r ~/DCIM/* ~/Family/Photos/              # phone import, dedup happens silently
```

What MetaFS already does for them without requiring skills: duplicate
photos copied from WhatsApp and the camera app deduplicate by content
[now]; deleting a photo goes to trash, not oblivion — `undelete` recovers
the tax form they purged in panic [now]; `find ctime:2024/04..2024/05`
finds "the papers around tax season" [now — date *ranges* parse as smart
dates; single dates like `ctime:2024/04/01` fall back to string equality
and match nothing, see Gaps]; and when the disk develops a bad sector,
`fsck hash` detects it deterministically instead of a JPG that renders
half-gray [now].

What they'd *love* from the spec'd-but-unbuilt features: "find photos with
Grandma in them" (faces [spec]) and "photos from Paris" (Geonames [spec]) —
both are exactly the spec's flagship demos, and both are exactly why this
persona would care about MetaFS at all. This is the sharpest gap: the
personas with the least patience for manual `meta --` commands are the ones
who need automatic extraction the most.

**Comparison**: commercial cloud (Google Photos, iCloud) does the
automatic-extraction part *better today* — but at the cost of their data
living in someone else's silo, original quality compressed, no tax
documents, and no export. For a self-hosted alternative the honest verdict
is: MetaFS's foundation is stronger than any self-hosted photo tool's
(most store metadata in sidecar files that break on move). With the
thumbnail pipeline and web gallery landed [now], the remaining blockers
for this persona are full EXIF (dates, orientation) and a browsable UI
on top of the REST routes.

## Persona 7 — The Agentic AI ("I need a memory, not a filesystem")

**Profile**: an autonomous agent that must find, reason about, and organize
files across long sessions — for itself and on behalf of the human personas
above. Its current best option is guessing paths and `grep`-ing, which
fails silently.

**How it uses MetaFS** — the REST API is this persona's native language
[now]:

```sh
# authenticate once
curl -X POST metafs:8080/auth/login -d '{"user":"agent","secret":"..."}'
# find by meaning, not by path (query objects express AND)
curl "metafs:8080/photos/items?{\"find\":{\"tags\":\"family\"}}"
curl "metafs:8080/lab/items?{\"find\":{\"fts\":\"stochastic gradient\"},\"limit\":20}"
# write context back as metadata — its own memory, durable across sessions
# (via mfs meta / RPC itemMetaSet; a REST metadata-write route is a gap)
mfs --volume lab meta --agent.summary="Q3 report draft" <uid>
# inventory reasoning
curl "metafs:8080/hoard/items?{\"find\":{\"size\":{\"$gt\":1000000000}},\"count\":1}"
```

Why MetaFS is unusually well-suited as agent infrastructure [now]:
**structured, typed queries** (MQL) beat filename-guessing; **stable uids**
don't break when a human renames a file; **free-form JSON metadata** gives
the agent a durable place to write *its own* findings (summaries,
embeddings later, provenance) with dot-notation keys; **tags** ground it in
the human's vocabulary; **enforced `mode` bits** give least-privilege
scoping (an agent that may read photos may not purge them); **loopback-only
default binding + JWT** keep an internet-facing agent surface sane;
**trash, not delete** means agent mistakes are reversible by design.

The trigger system [spec] is the missing piece that would make this
persona *reactive* rather than poll-driven: handlers that run on
create/update/delete events let an agent be notified when new photos land
instead of scanning. That is the single highest-leverage unbuilt feature for
the AI persona.

**Comparison**: agents + plain FS = brittle path heuristics; agents +
vector-store-only "memory" = expensive, lossy re-ingestion with no
source-of-truth link; agents + Zotero = no general API for arbitrary
content. MetaFS's bet is strong: it is the queryable, permissioned,
content-addressed memory layer an agent can treat as ground truth — but
**only for text today**: without image/PDF/video handlers [spec], an agent
cannot *understand* most human data, only catalog it.

## Where MetaFS shines (cross-cutting)

1. **Metadata that cannot fall off.** Keys are attached to `uid`, not to
   filenames, so renames and moves never orphan them. This is the single
   deepest difference from sidecar-file ecosystems (XMP-in-`*.xmp`,
   `.gitattributes`, Lightroom catalogs) [now].
2. **Retrieval by content, not by navigation** — across every persona. FTS +
   MQL + smart values replace the "where did I put it" game [now].
3. **Dedup + integrity from content addressing** — the same hash = one
   blob; `dup` and `fsck hash` turn the hoarder's and family's silent risks
   into queries [now].
4. **One system for every media type.** Zotero (papers), digiKam (photos),
   git LFS (blobs), and a NAS (the rest) become one store with one query
   language [now] — this replaces *N indexing daemons scanning the same
   disk* with one index in the filesystem itself.
5. **A native machine interface**: REST + JSON + MQL + enforced modes.
   Humans get FUSE and (later) a gallery; agents get a real database-like
   API over files [now].
6. **Safety by default**: trash on delete, `fsck`, 0600 content store, PBKDF2
   + JWT, loopback-only servers [now].

## Honest gaps & prioritized feature requests

Priority = (persona leverage) × (spec alignment). The first three unblock
four personas at once.

### P0 — blocking the highest-value personas

1. **Metadata-extraction handlers (image/EXIF, PDF, audio, video, text
   stats)** [spec, handbook §9]. Without them the family archivist must
   hand-tag 40k photos, the student's PDFs are invisible to `fts`, the CAD
   designer's exports are opaque, and the agent can only catalog, not
   understand. This is *the* gap between the vision and the product.
   **Partially addressed**: an extraction plugin framework now exists —
   built-in handlers (text stats, HTML, JPEG/PNG/GIF dimensions, MP3
   ID3v2, heuristic PDF page count) run automatically on every write,
   external command plugins load from `extractors.json` (e.g. exiftool
   for full EXIF), and `mfs extract <uid>|--all` re-runs them on demand
   [now]. EXIF capture date and orientation are now extracted by the
   built-in JPEG handler (`image.mtime` per spec quickreference,
   `image.orientation`) [now]. Still missing: video, and OCR [gap].
2. **Web content streaming + write/upload routes** — ~~the web layer is
   read-only today~~ **landed**: `GET /{volume}/files/{uid}` streams
   content binary-safe with the item's MIME type and single/suffix
   `Range` support (206/416), `PUT /{volume}/files/{name}?parent=`
   uploads raw bodies (extractors run on write), plus `POST .../meta/
   {uid}` (JSON patch), `POST .../mkdir/{name}`, `DELETE .../files/{uid}`
   (trash), and `POST .../extract/{uid}|--all` routes — all behind JWT
   [now]. This exceeds upstream's read-mostly REST. Multi-range requests
   are served as `multipart/byteranges` and uploads carry resumable
   chunk semantics via `Content-Range` (staged chunks, `bytes */total`
   probe, 308 resumeIncomplete) [now].
3. **Thumbnails (`thumb.*`) + a minimal web gallery** [spec]. The
   non-technical persona has no interface at all until this exists.
   **Landed**: a thumbnail pipeline now runs like the extractors — a
   `ThumbGenerator` port (core) + a built-in pure-C++ image handler
   (PNG/JPEG/GIF decode, nearest-neighbor scale to 256px, PNG encode via
   zlib) [now]. Thumbnails are stored as ordinary content objects
   (content-addressed, deduplicated) and referenced via `thumb.hash`,
   `thumb.width`, `thumb.height`, `thumb.src` metadata, generated
   **on every image write**, lazily on first request, or manually via
   `mfs thumb --regenerate <uid>|--all`. Surfaced through the whole
   stack: `GET /{volume}/thumb/{uid}` (PNG), `GET /{volume}/gallery`
   (image items + thumb refs, `?limit=`), `item.thumb`/`item.thumbs`
   RPC methods, and `mfs thumb <uid> <dst>`; browsers can authenticate
   `<img>` requests via `?token=<jwt>` [now]. Pad-to-square for a pretty grid landed: `METAFS_THUMB_SQUARE=1`
   centers thumbnails on a transparent square canvas and records the
   padded dimensions [now]. Video poster frames landed too: a
   `PosterProvider` plugin (`METAFS_POSTER_CMD='<mimes>:<command>'`,
   e.g. an ffmpeg one-liner) extracts a still frame which is scaled
   like any image [now]. Lossless WebP decodes natively in the built-in
   generator (VP8L: predictors, palette, color cache and LZ77) so
   thumbnails and `image.width`/`image.height` extraction work for
   `image/webp` [now]; lossy WebP (VP8) and HEIC decode via the poster
   provider (`METAFS_POSTER_CMD='image/webp,image/heic:dwebp ...'` etc.)
   [now].

### P1 — strong differentiators

4. **Trigger/plugin system** [now] — enables the reactive agent, watch
   folders, and external indexers without core changes. The port/adapter
   architecture is already shaped for it. **Landed for extraction**:
   extractors are plugins (core port + registry + built-in + external
   commands), triggered on write and on `mfs extract` [now].
   **Generalized trigger system landed**: `Trigger` port +
   `TriggerService` (spec programming guide 1.1) fires item events
   (`create`, `update`, `meta`, `open`, `mkdir`, `delete`, `undelete`,
   `purge`) and volume events (`init`, `fsck`, `fsinfo`, `format`) at
   plugins, with per-trigger failure isolation; external-command
   plugins from `<root>/triggers.json` (like extractors.json); manual
   fire + listing via `mfs trigger [handler] [event] [uid]` (upstream
   `mtrigger`) [now].
   Related small fix: ~~wire `parseRelativeDate` into `termToQuery`~~
   **fixed**: relative and absolute dates now work on any `*time`/
   `*date` key in `find` and `meta` [now].
5. **Location: Geonames lookup + `location:` queries** [now] —
   ~~flagship consumer feature ("photos from Paris"); the query-language
   plumbing (smart values, distances) already exists.~~ **Landed**: a
   `GeoLookup` port + Geonames adapter (cities500-style TSV dump at
   `<root>/cities500.txt`, built-in fallback cities), `$near` (haversine)
   in the query language, write-time enrichment (`meta
   --location.city=Berlin` stores `location.lat`/`long`/`country`),
   find-time city resolution (`find location:Paris`,
   `location:city=X,country=US,dist=200km`, raw `lat=..,long=..`,
   bare `location:` for any located item).
6. **Recursive tree import/export (`put -r`, sync, or `metafs-rsync` with
   mtime preservation)** [gap] — ~~every bulk persona needs it; today's
   file-by-file `put` makes the hoarder's migration a script-writing
   exercise. (FUSE `cp -r` works but loses `mtime` semantics.)~~ **fixed**:
   `mfs put -r <dir> [--parent <uid>]` imports a whole directory tree
   (folders created, files uploaded, `mtime` preserved on every item) and
   `mfs get -r <uid> <dst-dir>` exports a folder tree back to disk with
   `mtime`/`atime` restored via `utimensat` [now]. Re-running `put -r` is
   idempotent: existing folders are reused by name (content dedup makes
   re-uploading files cheap). ~~Also add multi-term AND support to CLI
   `find`~~ **fixed**: `find` now ANDs all metadata terms and intersects
   `fts:` terms [now].
7. **`marc` archive format** [now] — ~~the off-volume backup story for
   the hoarder and family NAS; also the migration path between
   databases.~~ **Landed**: self-describing `MARC1` format (per-item
   metadata JSON + content, manifest at the end); `mfs marc c|a|t|x
   <archive> <uid>...` with `+v` verbose and folders archived
   recursively; extraction restores the tree (parent remapping),
   re-verifies content hashes (mismatches reported and skipped), fires
   `export`/`import` triggers, and is available through the full API
   surface (Local/Pg/Remote, RPC `archive.*`, CLI) [now].
8. **First-class version chains** [now] —
   ~~`version` is bumped but history isn't navigable ("show me revision A
   of the bracket"). Consider keeping prior hashes addressable since
   content storage is already immutable.~~ **Landed**: overwriting a name
   now links revisions into a navigable chain — the new item records
   `prior` (its predecessor's uid) and the replaced one `next` (its
   successor). Prior revisions move to trash (recoverable, hidden from
   listings) but stay fully addressable: `get <prior-uid>` returns the
   original bytes since content storage is immutable; only `purge`
   removes content (and splices the chain around the purged revision so
   it stays navigable). `version` derives from the replaced item (v1 →
   v2 → v3 per name), identical-content re-puts refresh in place, and
   content-addressing means a write that cycles back to old content
   reuses that uid at a new version. Surfaced as `mfs versions <uid>`
   (newest first, `-j` for JSON), `item.versions` RPC, and
   `itemVersions` on the whole API surface.

### P2 — important for scale and multi-user

8b. **Per-user quota / space accounting** [now] — network admins set a
   storage cap per user (`mfs quota <user> --set 10GB`, `-1` = unlimited,
   enforced on every write with a clear `too_large` error), and any user
   sees their own live usage (`mfs quota [user]`: usage/available/items,
   summed across volumes; dedup refreshes don't grow usage, trash frees
   it). Available via CLI, RPC (`user.quota`/`user.quotaSet`), and the
   whole Access API surface.

8c. **fsck orphan sweep** [now] — `mfs fsck orphan` (also part of the
   default pass set) walks the content store via the Storage port's new
   `list()` and reports objects no metadata points at (item hashes and
   `thumb.hash` of live *and* trashed items count as referenced, so a
   recoverable trash item is never a false positive). Local backend walks
   the shard tree; S3 reports the gap explicitly rather than lying with an
   empty listing. Surfaced on the whole API surface (`fsck` passes list).

8d. **Multi-volume find** [now] — `mfs find --all <terms>` fans a query
   out across every volume (metadata terms, fts: terms, and the bare-term
   fallback each run per volume) and annotates every hit with its
   `volume`, so the hoarder with three archive volumes can finally answer
   "where *is* that file?" in one command.

8e. **Volume sharing grants / ACLs** [now] — beyond owner/mode bits
   (security plan §8): the volume owner or an admin grants another user
   `read` or `read-write` access per volume (`mfs volume grant <vol>
   <user> [--rw]`, `revoke`, `grants` to list; RPC `volume.grantAdd` /
   `volume.grantRevoke` / `volume.grants`). A grant lets the user read
   (or with `--rw`, also write and create) items whose mode bits would
   otherwise deny access; grants are scoped per volume, the owner can
   never be granted (they already have full access), and only the owner
   or an admin manages grants. Enforced across the whole item API.

9. **Aggregation pipeline** (`$group`/`$sum`/`$avg`) [now] — "papers per
   topic", "GB per MIME" as one query instead of client-side loops:
   `mfs agg '<pipeline>'` (or `@file`) runs the spec's MongoDB-style
   pipeline (`$match`, `$project`, `$unwind`, `$group`, `$sort`, `$limit`,
   `$skip`, `$sample`; accumulators `$sum`/`$avg`/`$min`/`$max`/`$push`/
   `$addToSet`; expressions like `$add`/`$multiply`/`$toUpper`/`$concat`)
   server-side over the volume, with read permissions enforced (unknown
   stages and accumulators are rejected per the security plan). Also
   available as `item.aggregate` RPC and on the whole Access API surface.
10. **Group/ACL + volume-sharing grants** [spec, security plan §8] —
    family and lab sharing beyond owner/mode bits.
11. **Smart-date correctness in queries and `meta`** ~~[now-gap, bug]~~
    **fixed**: keys ending in `time`/`date` are now typed as dates
    everywhere — year/month/day values expand to whole-unit windows,
    `~` gets time-proportional margins, relative dates resolve to
    points, and `meta --otime=1848` stores the 1848-07-02 timestamp
    [now].
12. **FTS beyond plain text** [now, via pluggable provider] — OCR for
    scanned tax PDFs (the family persona's documents are scans, not
    digital text) plugs in without a hard dependency: a new TextProvider
    port feeds the full-text index for non-text MIMEs, and the
    admin-configured `METAFS_TEXT_CMD` ("application/pdf:pdftotext %f -",
    or an OCR wrapper for image/*) runs the external tool per item on
    write and re-index (stdout = text; empty output = not indexed).
    Non-text items stay unindexed until a provider is configured, so
    nothing changes for existing setups. True built-in OCR (#15's cloud
    services aside) would still need a tesseract-class dependency —
    deliberately out of scope here.
13. **Index coverage/perf** [now] — per-key metadata indexes via the
    architecture plan's backend support: `mfs volume index <vol> <key>`
    (plus `unindex`, `indexes`) creates a `json_extract` expression index
    (SQLite) or a functional `meta::json->>` index (PostgreSQL), scoped
    per volume and cascaded on volume drop; only the owner or an admin
    manages indexes. `find` transparently uses the index for single-key
    equality queries (strings and numbers), falling back to the scan for
    operator queries or unindexed keys, so `hist` and `find` now scale at
    hoarder scale. Also available as `volume.indexAdd`/`indexDrop`/
    `indexList` RPC and on the whole Access API surface.
14. **Saved searches / smart folders** [now] — persistent queries the
    student and family user can pin as "views"; pairs naturally with the
    no-topology design: `mfs search save <name> <query-json>` stores a
    named query per (volume, user) (`rm`, `list`, `run` manage and
    execute them; RPC `search.save`/`search.delete`/`search.list`/
    `search.run` and the whole Access API surface). Re-running a saved
    search executes it under the *caller's* permissions and transparently
    uses per-key indexes (P2 13) for single-key equality queries, so a
    pinned view stays fast at hoarder scale. Volume drop cascades saved
    searches; a name taken by another user is not silently replaced.
15. **Faces/objects/sentiment cloud services** [spec, cloud.md] [now] —
    optional `SemanticsProvider` adapter: an admin-configured external
    command (METAFS_SEMANTICS_CMD='<name>:<mimes>:<cmd>') whose JSON stdout
    is merged under `semantics.*` via `mfs analyze <uid>` / RPC
    `item.analyze`. Credentials resolve from METAFS_CLOUD_<NAME>, then
    $XDG_CONFIG_HOME/metafs/<name>, then /etc/metafs/<name>.

## Summary verdict

The foundation is the right one: no competitor combines (a) metadata that
survives renames, (b) content queries, (c) dedup + integrity, (d) a real
query API, and (e) enforced multi-user permissions in a single self-hosted
store. For text-centric users (developer, agent, parts of the student's and
researcher's work) MetaFS is *usable today* and already better than the
alternatives. For media-centric personas (family, CAD, parts of the
researcher's and student's work) the value is real but latent — it
materializes only when extraction handlers, web content access, and
thumbnails land — **all three of which have now shipped** (extraction
plugin framework with on-write triggers, web upload/stream routes, and
the thumbnail pipeline + gallery). The P0 baseline is done; the next
compounding steps are the P1 items: recursive import/export (#6),
location queries (#5), and the generalized trigger system (#4).
