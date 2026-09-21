# MetaFS Handbook (extracted)

> Extracted from https://metafs.org/handbook.html — CC BY-SA 3.0, René K. Müller (2013–2019).
> NOTE: the upstream page is 50+ pages long; this extraction is faithful to the
> source but **truncated by the extraction tool after section 3.2.9** (mfsinfo).
> Sections 4–13 (Mounting, Volumes, Time, Item Types, Technical Overview,
> Handlers, Configuration, Backends, Updates) are summarized here from the
> table of contents, cross-references in other pages (FAQ, Quick Reference,
> Programming Guide) — see the sibling files for those details.

## Table of Contents (upstream)

1. Notions
2. Fundamentals
3. Installed Programs
   * 3.1. metafs (usage, examples)
   * 3.2. metabusy (mls, mfind, mtag, mmeta, mrm, mcp, mdup, mfsck, mfsinfo, mtrigger, marc, additional functionality, metabusy.conf)
4. Mounting (metafs vs mount, /etc/fstab, metafs -u vs umount)
5. Volumes (create & mount, backup, restore, format)
6. Time (ctime, mtime, utime, otime, atime)
7. Item Types (folder, node, custom types, mls & types)
8. Technical Overview
9. Handlers (system handlers: hash, version, image, video, audio, text, html, pdf, odf, epub, msword, location, unarchive, barcode, various; writing handlers)
10. Configuration (per volume configuration)
11. Backends (UNIX Filesystem, IndexDB, MongoDB/TokuMX, PostgreSQL, Elasticsearch)
12. Updates
13. Word Index

## 1. Notions

*   **metadata**: data describing data
*   **volume**: a volume is a closure which contains a dataset
*   **mount**: a volume is mounted to an empty folder and appears there
*   **handler**: a handler is a small program or function extracting more metadata
*   **trigger**: a trigger is an event which occurred to an item or the volume itself

## 2. Fundamentals

A MetaFS volume is a collection of items, where each item has free definable
metadata in form of key/value pairs, whereas the value can be a

*   string, e.g. `"hello world!"`
*   integer, e.g. `108867`
*   float, e.g. `2037759.05721`
*   array (ordered list of values) or an
*   object (unordered list of key/value pairs)

using the JSON notion. The metadata of an item is an object.

A few metadata keys are predefined for an item, and handled by the core of the
file system:

*   `uid`: unique identifier, main reference & identifier of the item
*   `otime`: origin time, when data (virtual, digital or analog) came to be (media independent)
*   `ctime`: creation time, when it was created in the file system
*   `mtime`: modification time, when it was modified (it can be earlier than ctime, `cp -p` preserving modification time)
*   `atime`: access time, when data was accessed for writing or reading
*   `utime`: update time, it's when the item was updated the last time, including when metadata was changed
*   `size`: size of content in bytes
*   `hash`: the hash of the actual content (SHA256 hex)
*   `mime`: MIME type of the actual content

Optionally following keys are used to help to imitate the UNIX file system,
kind of first use case of MetaFS:

*   `name`: name or filename; there are no restrictions in regards of character set, it can contain special character like `[/, : '"][1]`
*   `parent`: the item resides below a parent, must reference existing `uid`, (`parent` = 0 means its parent is root)
*   `type`: type of item, by default not defined, if it's a folder its type is `folder`
*   `tags`: tags (array of terms)
*   `mode`: UNIX user, group and others read/write/executable bits[2]

These are the fundamental keys on the metadata of the item, all other keys you
are free to use. For example, a service which has been added as plugin/handler
handles the `location.*`, another handles `image.*` to store image specific
data, or `thumb.*` contains thumbnail specific information, usable for a web
frontend of MetaFS.

> 1. this might cause problems when accessing MetaFS using the UNIX filesystem
>    layer, but you can still access such an item using dedicated MetaFS tools
>    like `mls`, `mmeta,` or `mfind`; the UNIX filesystem restriction should not
>    limit MetaFS capability, as the UNIX filesystem is just one way among other
>    ways to access the dataset
> 2. Permissions aren't enforced yet but stored

## 3. Installed Programs

### 3.1. metafs

The main program is the `metafs` executable, it handles

*   creating volumes,
*   mounting and unmounting volumes and
*   provides some basic information about volumes

Note: volume name can have [a-z0-9_-], all other characters are mapped to
lowercase or are truncated:

```
alpha -> alpha
Alpha -> alpha
Beta01 -> beta01
%.Beta^$#@01 -> beta01
```

#### 3.1.1. Usage

```
MetaFS usage: metafs [options] [<volume>] [<mountpoint>]
   volume            volume name, e.g. "alpha"
   mountpoint        empty directory, e.g. Alpha/
   options:
      --version                    print version only
      -v, -vv or --verbose         increase verbosity
      -h or --help                 help message (this one)
      -u or --umount               unmount a volume
      -f or --force                force umount
      -a or --all                  show all volumes (also unmounted)
      -fg or --foreground          remain in foreground (no daemonizing)
      -c <conf>                    consider additional configuration
      --conf=<conf>                     "                   "
      -[variable] <value>          override configuration, e.g. -root /opt/metafs/
      --[variable]=<value>              "                   "
```

#### 3.1.2. Examples

Create new volume or use existing volume and mount it to the mountpoint:

```
% mkdir Alpha/
% metafs alpha Alpha/
```

Unmount volume "alpha" via volume name or mountpoint:

```
% metafs -u alpha
% metafs -u Alpha/
```

Show state of volume:

```
% metafs alpha
<alpha> [/var/lib/metafs/volumes/alpha] on /home/kiwi/Alpha
```

Listing mounted volumes:

```
% metafs
<alpha> [/var/lib/metafs/volumes/alpha] on /home/kiwi/Alpha
<beta> [/var/lib/metafs/volumes/beta] on /home/kiwi/Beta
```

List mounted volumes with details (`metafs -l`):

```
<alpha>
     ctime: 2014/10/24 08:32:19.229 (17days 3hrs 39mins 36secs ago)
       cwd: /home/kiwi
     mount: /home/kiwi/Alpha
      path: /var/lib/metafs/volumes/alpha
       pid: 6849
     stime: 2014/11/09 14:41:07.684 (21hrs 30mins 47secs ago)
       uid: 14d0cbbc44a1ff3d3b69e7207f81ecf8-544a0e93-e3ab41
      user: kiwi
   version: MetaFS 0.3.19 (Perl v5.18.2, Fuse 0.16.1 / 2.9, MongoDB v0.705.0.0 / 2.4.9, Elasticsearch 1.14)
```

`metafs -l -a` lists mounted & unmounted volumes with details.

### 3.2. metabusy

`metabusy` is a program which provides functionality of `mls`, `mfind`,
`mfsck`, `mfsinfo` etc. (`% metabusy ls` == `% mls`). Program shortcuts:

*   `mls`: listing items in a folder, like `ls`
*   `mfind`: find anything in your filesystem
*   `mmeta`: manipulate the metadata direct
*   `mtag`: tag a file
*   `mrm`, and `murm`: delete, undelete & purge
*   `mcp`: copy item / file with metadata
*   `mdup`: find duplicates
*   `mfsck`: perform filesystem check
*   `mfsinfo`: show filesystem info
*   `mtrigger`: list, issue or purge triggers
*   `marc`: archive items / files

Hint: `metabusy` as well all shortcuts only work as long you are within a
mounted volume, even if it's empty.

#### 3.2.1. mls

```
% mls -l AA.txt
AA.txt
       uid: fc55b6984f55bbf3586f5cd1c1155368db5647345303d3aed9390eaf052fee74
      size: 15 bytes
      mime: text/plain
     otime: 2013/12/18 11:58:50.691 (1hr 1min 57secs ago)
     ctime: 2013/12/18 11:58:50.691 (1hr 1min 57secs ago)
     mtime: 2013/12/18 11:58:50.751 (1hr 1min 57secs ago)
     utime: 2013/12/18 11:58:50.751 (1hr 1min 57secs ago)
     atime: 2013/12/18 11:58:50.751 (1hr 1min 57secs ago)
      hash: 1341566a646b4e759d3cf63e8e59be9c52d47d55701d7f941334b58030460eb6
      text:
      excerpt: this is a text
   version: 1
```

`mls -L` long listing but raw numbers (times in UNIX epoch seconds);
`mls -j` long listing as JSON (the full metadata object of the item).

Options:

*   `-l` long listing, display all metadata of the item
*   `-t` list order according utime (not name alphabetically)
*   `-sort=key` sort according specific key, e.g. `-sort=size` or `-sort=text.uniqueWords`
*   `-r` reverse list order
*   `-u` show uid not (file)name
*   `-L` long listing, but times and numbers aren't "pretty" formated but displayed raw
*   `-j` long listing as JSON
*   `-g` does reverse lookup of location (lat/long -> location.city, location.country)
*   `-o=format` list entries with defined format, e.g. `-o='${name} (${uid}) ${mtime}'`
*   `-a` show also internal metadata (only for debugging purposes)
*   `-e` consider arguments are regular expression

#### 3.2.2. mfind

`mfind` searches the volume; by default the **name**, **tags**, **full text
search** (fts) and **location** (see `conf/metabusy.conf` the `find` section),
or by a dedicated key:

```
% mfind something
% mfind -l something
% mfind -l -t something
% mfind -u something                     # just list the uid instead of the name
% mfind -ltr '-o=${name}' something      # define your own output format
% mfind hash:6c69466e5589c0d38a333....    # find items based on a specific key
% mfind uid:f6af7cb8431c505d9373bf42f3c4e...
% mfind type:folder
% mfind mime:image/jpeg
% mfind 'mime:image/*'
% mfind image.width:512
% mfind location:lat=40,long=7           # search GPS coordinates
% mfind location:Zurich
% mfind location:city=Zurich
% mfind location:dist=20km,city=Zurich
% mfind location:                          # list all items with location information
% mfind image.width:300..500               # catching ranges
% mfind image.width:~300                   # "about"
% mfind 'image.width>300' 'image.width<500'  # two independent queries, combined with AND
% mfind -qJ '{"image.width":{"$gt":300, "$lt":500}}'   # MongoDB query data structure
```

##### 3.2.2.1. Regular Expression

Regular expressions can be enabled with `-e` or enclose the term with two `/`:

```
% mfind -e -i -sort=size -r name:qemu
% mfind -ei -sort=text.uniqueWords -r name:qemu
% mfind -sort=size -r name:/qemu/i
```

##### 3.2.2.2. Equality, Inequality or Not Equal

*   `:` or `=` for equality, e.g. `mime:image/jpeg` or `mime=image/jpeg`
*   `!=` is not equal, e.g. `mime!=image/jpeg`
*   `>`, `>=`, `<`, `<=` are the inequalities 'greater than', 'greater than or
    equal', 'less than' or 'less than or equal', e.g. `mtime<2015/01/01`
*   `==` is equality, and disregards any interpretation such as *Smart Value*
    and regular expression, e.g. `name==/text/` searches for an item with name `/text/`.

##### 3.2.2.3. Smart Expressions / Ranges

*   `~` means **about**, e.g. `mfind size=~10000` (numerical a margin of +/-15%
    is applied, or on dates something meaningful)
*   *num1* `..` *num2* is **range**, e.g. `mfind size=1000..2000`, which equals
    to 1000 >= `size` <= 2000

For keys which are type `date` like `*time` keys, some meaningful ranges are
applied:

*   `otime=~2014` looks for 2014/07/02 +/- 12 months
*   `otime=~2014/04` looks for 2014/04/15 +/- 30 days
*   `otime=~2014/04/20` looks for 2014/04/20 12:00:00 +/- 24 hours etc
*   `otime=~2013..2014` looks for 2013/01/01 00:00:00 >= to < 2015/01/01 00:00:00

##### 3.2.2.4. Smart Values

*   **Absolute dates** (for keys typed `date`): `120AD`, `20BC`, `YYYY`,
    `YYYY/M`, `YYYY/MM/DD`, `YYYY/MM/DD HH:MM`, `YYYY/MM/DD HH:MM:SS`
*   **Relative timing**: `{number} {unit} ago|ahead` with units s/sec, m/min,
    h/hr, d/dy, w/wk, mo, y/yr, decades, centuries, millenia
*   **Memory & storage size**: `KB/KiB`, `MB/MiB`, `GB/GiB`, `TB/TiB`, `PB/PiB`,
    `EB/EiB`, `ZB/ZiB`, `YB/YiB` (1024^n)
*   **Large numbers**: `K`, `M`, `G`, `T`, `P`, `E`, `Z`, `Y` (1000^n)
*   **Distances**: nm, um, mm, cm, dm, m/mt, km, `"`/in, `'`/ft, mi, nmi,
    au/AU, ly, pc

##### 3.2.2.5. Time Duration

*   ns, us, ms, s, m, h, d, w, mo, y, decades, centuries, millenia
*   **Percent**: {number}`%`, e.g. `20.5%` for 0.315 (`mfind 'image.theme.black>=30%'`)

Examples:

```
% mfind 'mtime:~10days ago'
% mfind 'image.pixels=5..10M'
% mfind 'size=10..50MB'
% mfind 'ctime=2015/01..2015/06'
% mfind 'mtime=~2014'
% mfind audio.duration=4min..8min
% mfind video.duration=50min..2hrs
```

Options (of mfind): `-v`, `-l`, `-t`, `-sort=key`, `-e` (regex), `-i`
(case-insensitive), `-r`, `-u`, `-L`, `-j`, `-g`, `-o=format`, `-a`, `-q` (query
expression, JSON default), `-J` (JSON query language), `-P` (Perl), `-f` (a
file as input, '-' is STDIN).

#### 3.2.3. mtag

```
% mtag +meadow violet_sunset.jpg      # add tag
% mtag +red,orange violet_sunset.jpg # add multiple tags
% mtag -red violet_sunset.jpg        # remove tag
% mtag violet_sunset.jpg              # list tags
% mtag =blue violet_sunset.jpg       # set tags (removes existing ones)
% mtag = violet_sunset.jpg            # remove all tags
% mtag --key=mytags +red sample.txt  # alternative key (default 'tags')
```

#### 3.2.4. mmeta

`mmeta` allows to add and remove metadata:

```
% mmeta "--extra=extra field with some information" AA.txt
% mmeta --extra AA.txt           # display just a key
% mmeta --extra= AA.txt          # remove a key
% mmeta -l "--extra=something else" AA.txt
```

Setting locations:

```
% mmeta -l --location.city=Steinhausen --location.country=CH AA.txt
% mmeta --location= AA.txt       # remove location
% mmeta --location.lat=40 --location.long=7 AA.txt
```

Setting dates (`mtime` and `otime` are permitted to be changed; `ctime, utime,
atime` have to be consistent and remain system controlled):

```
% mmeta '--mtime=1848/01/01 01:02:03' AA.txt
% mmeta --otime=1848 AA.txt          # year only: half year in assumed
% mmeta --otime=1848/04 AA.txt       # month only: half month in assumed
% mmeta '--otime=2 weeks ago' AA.txt
% mmeta --otime==10000 AA.txt        # == : verbatim, no Smart Value parsing
```

Note: defining just the year sets actual time half year in, or half month in,
or half day in — this emulates common sense ("a document from 1848" means
somewhen in the year 1848). With `mfind otime:1848..1849` the range is
interpreted as full years.

Options: `-l`, `-u` (uid instead of filename), `-L`, `-j`, `-a`.

#### 3.2.5. mrm

By default it's fine to use `rm` to delete files; if trash bin is enabled in
`conf/metafs.conf`, the item resides in the trash:

*   `-t`: view trash bin
*   `-u`: use uid instead of (file)names
*   `--undelete`: undelete items from the trash (same as `murm`)
*   `-r`: delete recursively
*   `-p`: purge trash bin

#### 3.2.6. mcp

Copy an item including the metadata: `% mcp AA.txt BB.txt`

#### 3.2.7. mdup

Lists possible duplicates in content (disregards the metadata for now). The
`hash`-handler needs to be enabled (by default it is) so duplicates can be
found.

#### 3.2.8. mfsck

Filesystem check with passes:

*   **data**: check data files (existence)
*   **metadata**: data files reverse to metadata consistency
*   **hash**: check data integrity
*   others check their own integrity (version, fts, snapshot etc)

Options: `--perform=pass1,passN`, `--skip=pass1,passN`; or direct list passes,
e.g. `% mfsck metadata hash`.

#### 3.2.9. mfsinfo

Displays basic information of the filesystem:

```
% mfsinfo
             volume: alpha
                uid: 415ecba1d21aae6e2c1f384b312e236f946c15aa23d630d2e84c587738990c70
              ctime: 2014/08/21 05:53:52.040 (28days 9hrs 20mins 55secs ago)
               path: /var/lib/metafs/volumes/alpha
              mount: /home/kiwi/mount
           fts size: 454,656
  location geonames: 138,673
     queue database: 0
     queue triggers: 0
     snapshot count: 0
      version dists: 1:17, 17:1
         total size: 10,597,508 bytes
        total items: 19
```

Information sections: `indexes`, `triggers`, `statistics`, `mongodb`, `trash`,
`size`, or the name of any handler. Options: `-l` (details), `-q` (trigger
queue), `-w` (all indexed words), `-a` (all), `-j` (JSON), `-L`.

#### 3.2.10–3.2.13. mtrigger, marc, additional functionality, metabusy.conf

*(see Programming Guide for triggers, and Quick Reference for marc)*

*   `mtrigger` [handler] [trigger] [uid|file]: fire a trigger to a handler,
  e.g. `% mtrigger text update *.txt`
*   `marc` archive format: `marc c a.marc ...` create, `marc a` add, `marc t`
  toc, `marc x` extract; modifiers `+v` verbose, `+z` compression, `+p`
  pretend; archive name `-` means stdin/stdout.

## 4. Mounting *(summary)*

A volume is mounted to an empty folder with `metafs <volume> <mountpoint>` and
appears there; it can be unmounted with `metafs -u` (by volume name or
mountpoint), `umount` also works; `/etc/fstab` can be used for mounting at boot
time.

## 5. Volumes *(summary)*

A volume is created implicitly on first mount (`metafs alpha Alpha/` creates
`/var/lib/metafs/volumes/alpha` if it doesn't exist). Volume names: [a-z0-9_-],
uppercase is mapped to lowercase, other characters are truncated. A volume can
be backed up (`metabusy backup`), restored (`metabusy restore`), formatted
(`metabusy format` — empties the volume) and dropped when unmounted
(`metafs -d vol`).

## 6. Time *(summary)*

*   `ctime`: creation time within fs/volume
*   `mtime`: modification time of data (may be earlier than ctime)
*   `utime`: update time (like mtime, but includes metadata changes)
*   `otime`: origin time, when the data came to be (e.g. date a book was written)
*   `atime`: access time (read or write)

All times are stored UNIX epoch (seconds since 1970/01/01 00:00:00 UTC,
negative numbers represent earlier dates), millisecond exact.

## 7. Item Types *(summary)*

*   `folder`: item with `type: folder`, references no content
*   `node`: item referencing content
*   custom types: free definable; `mls` displays types with `mls -l`

## 8. Technical Overview *(summary)*

The current implementation of MetaFS is done with Linux FUSE (Filesystem in
Userspace) which gives an interface to low level operations of dealing with the
filesystem, like creating new files, entering a folder etc; as such, all
existing programs dealing with the UNIX filesystem still work, additionally
MetaFS specific programs which provide access to the extended
MetaFS-functionality: metadata.

A volume contains: 1. data of items, 2. metadata of items, 3. indexes of
metadata, 4. full text search (FTS) index — each one can reside on a different
physical disk or machine.

## 9. Handlers *(summary)*

System handlers: `hash`, `version`, `image`, `video`, `audio`, `text`, `html`,
`pdf`, `odf`, `epub`, `msword`, `location`, `unarchive`, `barcode`, and various
others. Handlers are small programs/functions triggered by events (see
Programming Guide for the trigger system: init, fsck, fsinfo, format, open,
close, create/change, update, delete/undelete/purge, mkdir, meta, import,
export and custom triggers).

## 10. Configuration *(summary)*

Main configuration in `conf/metafs.conf` (JSON), per volume configuration in
`conf/metabusy.conf` and handler specific settings in
`conf/<handler>.conf` which are mapped to `$conf->{<handler>}`. `types` (string,
number, date, time etc) and `units` are specially treated and merged into
`$conf->{types}` and `$conf->{units}`.

## 11. Backends *(summary)*

*   **UNIX Filesystem**: data storage on plain filesystem
*   **IndexDB**: MetaFS own index database (in development), lifts the limits of
    the other backends
*   **MongoDB / TokuMX**: shared or dedicated MongoDB, tuning notes for Linux,
    MongoDB vs TokuMX comparison
*   **PostgreSQL**: supported as metadata backend
*   **Elasticsearch**: default full text search (FTS) backend

See FAQ for limits per backend (metadata size, item counts, indexed keys).

## 12. Updates *(summary)*

The handbook covers always the current and most up-to-date version of MetaFS.

## 13. Word Index *(summary)*

Alphabetical index of terms.
