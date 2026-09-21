# MetaFS FAQ (extracted)

> Extracted from https://metafs.org/faq.html — CC BY-SA 3.0, René K. Müller (2013–2019)

## 1. What's the current state of MetaFS?

Currently MetaFS is in closed "beta" state:

**Beta** (current state 2016/09):

*   **closed beta**: after an alpha state it moved on to closed **beta** state,
    where a 2nd implementation (partial rewrite) is done and has become more
    stable and performant.
*   MetaFS::Cloud dockerized to resolve complex dependencies

**Alpha** (former state 2015/10):

*   **highly experimental**: conceptually MetaFS is a rich file-system which
    extends the ordinary functionality with powerful features for the user.
*   **features are subject of quick changes and improvements**: due the
    experimental state features are tested, extended and adjusted rapidly.
*   **limitations are addressed and resolved**: the current "proof of concept"
    implementation has some limitations which are addressed, e.g. fully
    indexed key/value of the entire metadata of an item.
*   **unstable**: it's nowhere near production quality, yet, during the coming
    release cycles the core will become more stable and reliable.

## 2. How do I switch MongoDB Backend?

If you like to migrate from MongoDB 2.6.1 or earlier to MongoDB 3.0.1 or later,
in particular with WiredTiger storage engine, or using TokuMX (MongoDB
compatible).

*   either run 2nd MongoDB at a new port (e.g. 27024) or
*   switch MongoDBs in between

### 2.1. Backup/Restore Approach

Given `alpha` is the volume name, and `Alpha/` the mounting point:

```
% metafs alpha Alpha/
% cd Alpha/
% metabusy backup
% cd ..
% metafs -u alpha
```

at this point you either turn off the old MongoDB and start the new MongoDB, or
connect the MetaFS volume with the new MongoDB running at an alternative port
(e.g. 27024):

```
% metafs alpha Alpha/
```

or

```
% metafs --mongo.port=27024 alpha Alpha/
```

as next make sure the new `mongorestore` will be used by `metabusy`, then:

```
% cd Alpha/
% metabusy restore
```

Once you tested that the restore worked as expected, you may:

```
% metabusy purgebackup
```

### 2.2. Archiving Approach

Alternatively you can backup your volume with `marc` and format the volume,
unmount, remount and restore from the `.marc` archive, which will trigger
`update` event on all items and re-extract metadata, depending on amount of
items can be time consuming:

```
% marc cvz ~/alpha-backup.marc .
% metabusy format
% cd ..
% metafs -u alpha
```

at this point you switch MongoDB, or run on a new port, then

```
% metafs alpha Alpha/
% cd Alpha
% marc xv ~/alpha-backup.marc
```

## 3. What limits has MetaFS?

A volume contains:

1.  data of items
2.  metadata of items
3.  indexes of metadata
4.  full text search (FTS) index

and each one can reside on a different physical disk, or in case of FTS
(full text search) reside on another machine when using Elasticsearch
(default) as FTS backend.

### 3.1. Volume size

**MongoDB 2.4/2.6/3.0** (MMAPv1): Maximum of size of all metadata of all items
of a volume cannot exceed the virtual memory of the machine.

**MongoDB 3.0** (WiredTiger): (unknown)

**TokuMX 2.0**: (unknown)

**MetaFS::IndexDB**: Maximum size of a single index (of a key) cannot exceed
256TiB.

### 3.2. Item / file content size

The maximum size of content per items depends on the underlying filesystem:

*   **Ext4**: 16TiB
*   **XFS**: 8,000TiB (8EiB)
*   **ZFS**: 16,000TiB (16EiB)
*   **Btrfs**: 16,000TiB (16EiB)

### 3.3. Item / file count

**Ext4**: Maximum of 1EiB (1,048,576TiB) filesystem; further

*   **MongoDB 2.4/2.6/3.0** (MMAPv1): the maximum of metadata of a volume is
    **64TiB** (journaled MongoDB) or **128TiB** (non journaled MongoDB); given
    the metadata of a single item is about **~20KiB** average, ~**3 * 10^9**
    items are possible
*   **MetaFS::IndexDB**: **4 * 10^9** based on Ext4 limit

**XFS**: unknown; MetaFS::IndexDB: ~**4 * 10^12** items

**ZFS**: Maximum of 2^48 files; MetaFS::IndexDB: ~**4 * 10^12** items

**Btrfs**: Maximum of 2^64 files; MetaFS::IndexDB: ~**4 * 10^12** items

If a large amount of individual items is your use case, Btrfs or ZFS filesystem
is recommended.

### 3.4. Metadata

#### 3.4.1. Metadata total size

*   **MongoDB 2.4/2.6/3.0** (MMAPv1): Maximum of size of the metadata of a
    single item or file is **16MiB**.
*   **MetaFS::IndexDB**: unlimited, although the metadata of a single item has
    to fit into the physical memory, so a fraction (e.g. 1/10) of the physical
    RAM might be a good max size.

#### 3.4.2. Filename length

*   **MongoDB/TokuMX**: The maximum filename length is **16MiB** minus the
    other metadata of the item / file.
*   **MetaFS::IndexDB**: **unlimited**; insanely long filenames (>10,000
    characters) don't make sense, as the filename is mainly an identifier used
    for humans to memorize, conceptually MetaFS main item identifier is `uid`
    and globally unique.

#### 3.4.3. Depth

*   **MongoDB/TokuMX**: Maximum of depth of metadata key is **100** levels
    (99 dots), and **123 characters** at max.
*   **MetaFS::IndexDB**: **unlimited** levels, yet the underlying filesystem
    might pose limits to the total length of the key (Ext4/XFS/ZFS/Btrfs:
    **255 characters**).

#### 3.4.4. Amount of Indexed Metadata

All metadata is searchable, regardless about its possible indexed state:

*   indexed metadata: fast to lookup, fast sortable
*   unindexed metadata: slow to lookup, not sortable

**MongoDB & TokuMX**: only **64 metadata keys** being indexed as only 64
indexes per collection are supported. The system metadata keys are `uid`,
`name`, `parent`, `type`, `ctime`, `mtime`, `atime`, `utime`, `otime`, `mime`,
`size`, `hash`, `tags`, `title`, `author` — 15 are already used, 49 other keys
are available; about 35 custom keys are free to use. This is a severe
limitation currently.

**MetaFS::IndexDB**: **unlimited**; by default all key's values are indexed.

## 4. Memory Usage

Depending on the backend database, the memory usage and requirements vary:

*   **MongoDB** (MMAPv1/WiredTiger): uses up (all) available memory in order
    to do fast lookup in memory, virtual as well resident memory grows and
    cannot be limited.
*   **MetaFS::IndexDB**: 15-30MB at normal operation, all data resides on disk
    (indexes and metadata preferably on SSD, the data itself can reside on
    slower HDD).

## 5. What OSes are supported?

| OS | Supported |
|----|-----------|
| **Linux** | supported (Ubuntu 14.04 or Debian preferably) |
| **MacOS X** | support might come later |
| **Windows** | very unlikely (no FUSE) |

## 6. MetaFS on EC2 / KVM / VPS / LXC / Virtual Server

MetaFS in its current form uses Linux FUSE, so one has to make sure FUSE
kernel-module is available within the container / virtual machine:

| Platform | Works |
|----------|-------|
| Qemu-KVM | works |
| VirtualBox | works |
| AWS EC2 | works |
| DigitalOcean VPS | works |
| Commercial VPS | doesn't work (most providers do not support FUSE) |
| LXC | doesn't work (requires manual intervention) |
| Docker | works (requires `docker run --privileged=true ...`) |

## 7. Updates

*   2016/02/27: 0.6.0: updating "beta" state (rkm)
*   2015/03/24: 0.4.7: added "Memory Usage" (rkm)

**Authors**: rkm: René K. Müller
