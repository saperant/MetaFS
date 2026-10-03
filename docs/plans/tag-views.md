# Tag Views (US-20)

Design of the tag-based virtual directories in the FUSE adapter. This
closes the P1 "Project Juggler" gap: reference material stored once,
visible in every project it is tagged for (`tests/e2e_python/user_stories.md`,
US-20).

## Semantics

1. **The `.tags` tree.** Every tagged item is visible under
   `/.tags/<tag>/<name>` in the FUSE mount. Hierarchical tags nest as
   path components: tag `proj/thesis` places the item at
   `/.tags/proj/thesis/<name>`. Directory listings along the way show
   the next tag component, so `.tags` enumerates all tags,
   `.tags/proj` shows the `proj` tag's items plus sub-tags, and so on.
   `.tags` is a reserved name at the volume root: the virtual tree
   shadows any real item of that name.

2. **Configured view paths.** A JSON item `.tagviews.json` at the volume
   root holds a dictionary mapping a tag to a path relative to the
   volume root:

   ```json
   {"proj/thesis": "Projects/Thesis", "party": "PartyStuff"}
   ```

   Items carrying the mapped tag are also visible under that path. The
   path need not exist in the real tree: missing components appear as
   virtual directories. If the path *is* a real folder, its listing
   merges real children and tagged items.

   The config is an ordinary item: it is created and edited with any
   surface (`mfs put`, FUSE itself, the web UI later), travels with the
   volume, and works identically through the remote Access API. Values
   that are absolute, contain `..`, or live under `.tags` are ignored.
   The adapter caches the parsed config keyed on the item's
   uid/mtime/size, so edits are picked up without remounting.

3. **Name collisions.** A name that collides within a view (two items
   tagged `party` both named `dup.txt`, or a virtual name colliding
   with a real child) is reachable only in the explicit
   `<name>~<uid>` form. Colliding entries are listed that way, and the
   bare name does not resolve (the real tree wins where both exist).

4. **Precedence.** The real tree shadows views: a real item at a view
   path is authoritative, and mutations resolve to it. Within `.tags`,
   the tag hierarchy wins over colliding file names.

5. **Read-only.** The `.tags` tree and virtual view entries are
   read-only: `create`, `mkdir`, `unlink`, `rmdir`, `rename`,
   `truncate`, and writes through them return `EROFS`. Creating files
   works in real directories only (including real folders that also
   serve as view roots). Auto-tagging files dropped into a view dir is
   a possible later extension; the physical parent would be ambiguous
   today.

6. **Descending.** A tagged folder appears as a directory; paths below
   it resolve through the real `parent`/`name` hierarchy.

7. **Smart directories.** A JSON item `.smartdirs.json` at the volume
   root holds a dictionary mapping a virtual path to a chain of
   metadata keys — files appear under the virtual path in one
   directory per key:

   ```json
   {"Music": "audio.artist/audio.album",
    "Photos": "image.mtime:%Y/image.mtime:%m"}
   ```

   gives `Music/<artist>/<album>/<name>` and `Photos/<year>/<month>/
   <name>`. A key is a dotted metadata path; a numeric (epoch) value
   can carry a `:<strftime>` format (`%Y`, `%m`, local time). String
   values are used as directory names as-is ("/" is replaced with
   "_"); items without the key are simply absent from the tree, and
   a value no item carries is not a directory. Colliding names use
   the `<name>~<uid>` form. The same precedence, read-only, and
   live-config-reload rules as the tag views apply; the resolution
   order is real tree, tag views, then smart directories.

   Smart trees are materialized by the same components — FUSE mounts,
   `mfs ls <path>/`, path-addressed CLI commands (`mfs get
   Music/<artist>/<album>/<song>`), and the web `GET /{vol}/tree/`
   endpoints — with no per-interface code.

## Implementation

The resolution lives in one shared component, `src/accessapi/TagViews`:
views are presentation over existing Access API queries (`itemFind`
with `{tags: <tag>}` and `{tags: {$exists: true}}` — the query engine
already matches arrays by containment). No core or port changes.
`TagViews::resolve()` walks the `.tags` tree, then the real tree, then
the view paths; `TagViews::dirEntries()` produces merged listings;
`TagViews::blockedForWrite()` gates mutations (views are read-only).
The parsed `.tagviews.json` is cached on the config item's
uid/mtime/size so edits are picked up live.

Every user interface resolves through it:

* **FUSE** (`src/adapters/fuse/`): materializes the views as
  directories; `FuseAdapter::resolve/dirEntries/blockedForWrite`
  delegate to the component.
* **CLI**: `mfs ls` accepts paths — `.tags/...`, view paths, and real
  paths alike — and the plain root listing includes the `.tags` entry
  and the view roots.
* **Web/REST**: `GET /{vol}/tags` and `GET /{vol}/tags/{tag...}` browse
  the `.tags` tree; `GET /{vol}/tree/{path...}` lists any path (real,
  `.tags`, or a configured view path) with entry types. The web UI
  shell can build its browser on these endpoints.

Known cost: virtual directory listings scan all tagged items per
listing. Acceptable for alpha; a `volume index <vol> tags` index or a
tags table can optimize this later without interface changes.

## Related fix

`metafs-fuse` daemonizes via `fork()` inside `fuse_main()`. A SQLite
connection opened before that fork serves a stale WAL snapshot in the
child forever (SQLite documents this as undefined). The Access API is
now created lazily on first use — in the child — and the pre-mount
volume check closes its connection before `fuse_main()` runs
(`FuseAdapter` factory constructor, `src/bin/fuse_main.cpp`). Before
this fix, any item put via the CLI while a daemonized mount was live
could be invisible to the mount indefinitely.
