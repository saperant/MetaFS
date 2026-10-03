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

## Mounting a volume at login (systemd)

`metafs-fuse` mounts one volume per process, needs no root, and
daemonizes by default — for a systemd unit keep it in the foreground
with libfuse's `-f` so the service can be tracked and restarted.
User units do not read `~/.bashrc`, so `METAFS_ROOT` must be set in
the unit itself.

One volume, mounted directly at `~/MetaFS`
(`~/.config/systemd/user/metafs-fuse.service`):

```ini
[Unit]
Description=MetaFS FUSE mount (volume main at ~/MetaFS)

[Service]
Type=simple
Environment=METAFS_ROOT=%h/.local/share/metafs
ExecStartPre=/usr/bin/mkdir -p %h/MetaFS
ExecStart=%h/.local/bin/metafs-fuse --volume main %h/MetaFS -f
ExecStop=/usr/bin/fusermount3 -u %h/MetaFS
Restart=on-failure
RestartSec=2

[Install]
WantedBy=default.target
```

```sh
systemctl --user daemon-reload
systemctl --user enable --now metafs-fuse.service
```

Several volumes, one instance per volume, each mounted at
`~/MetaFS/<volume>` — use a template unit
(`~/.config/systemd/user/metafs-fuse@.service`):

```ini
[Unit]
Description=MetaFS FUSE mount (volume %i at %h/MetaFS/%i)

[Service]
Type=simple
Environment=METAFS_ROOT=%h/.local/share/metafs
ExecStartPre=/usr/bin/mkdir -p %h/MetaFS/%i
ExecStart=%h/.local/bin/metafs-fuse --volume %i %h/MetaFS/%i -f
ExecStop=/usr/bin/fusermount3 -u %h/MetaFS/%i
Restart=on-failure
RestartSec=2

[Install]
WantedBy=default.target
```

```sh
mfs volume create photos
systemctl --user daemon-reload
systemctl --user enable --now metafs-fuse@main.service
systemctl --user enable --now metafs-fuse@photos.service
```

The two layouts are mutually exclusive: `~/MetaFS` is either the
mount itself (single-volume unit) or a plain parent directory holding
the per-volume mounts (template units). A FUSE mount cannot be nested
inside another FUSE mount — starting a template instance while the
single-volume unit holds `~/MetaFS` fails with
`status=4/NOPERMISSION` (and `ExecStartPre` would create the volume
folder as a regular item inside the mounted volume).

Both units assume the binaries are in `~/.local/bin` and the storage
root is `~/.local/share/metafs` (a user-level install; the compiled-in
default `/var/lib/metafs` requires root). Adjust `METAFS_ROOT` if your
storage lives elsewhere. Manage the mounts with
`systemctl --user status|restart|stop metafs-fuse.service`
(or `metafs-fuse@<volume>.service`).

## Smart directories

Tag views and smart directories organize files by metadata without
moving them. A JSON item `.smartdirs.json` at the volume root maps a
virtual path to a chain of metadata keys; files appear under that path
in one directory per key:

```json
{"Music": "audio.artist/audio.album",
 "Photos": "image.mtime:%Y/image.mtime:%m"}
```

gives `Music/<artist>/<album>/<name>` and `Photos/<year>/<month>/<name>`
in the FUSE mount, `mfs ls Music/<artist>/`, path-addressed commands
(`mfs get Music/<artist>/<album>/<song>`), and the web tree endpoints.
Numeric (epoch) keys take a `:<strftime>` format; items without the key
are absent from the tree. The trees are read-only views — edit the
metadata or the config (edits are picked up live, no remount needed).
Tags have their own mechanism: every tagged item is visible under
`.tags/<tag>/<name>`, and `.tagviews.json` maps a tag to any path
(`docs/plans/tag-views.md`).

## Location lookup

Photos with GPS EXIF get `location.{lat,long,elevation}` extracted
automatically, and the closest city is filled in as
`location.city`/`location.country`:

* **Offline (default)**: a Geonames `cities500.txt` dump at
  `<storage-root>/cities500.txt` (columns per geonames.org, CC BY 4.0);
  a small built-in fallback table covers major cities when no dump is
  installed.
* **Online**: `METAFS_GEOCODER=nominatim` asks
  `https://nominatim.openstreetmap.org` (OpenStreetMap reverse
  geocoding; needs `curl`). Results are cached in
  `<storage-root>/geocache.tsv` on a ~1 km grid and throttled to one
  request per second per the Nominatim usage policy — bulk imports make
  one request per area, not per photo. `METAFS_GEOCODER_CMD` overrides
  the fetch command (a `URL` token receives the request URL) and
  `METAFS_GEOCODER_URL` the endpoint (e.g. a self-hosted Nominatim).
  The local dump stays as the offline fallback.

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
