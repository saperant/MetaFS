# MetaFS Programming Guide (extracted)

> Extracted from https://metafs.org/programming.html — CC BY-SA 3.0, René K. Müller (2013–2019).
> NOTE: extraction truncated near the end of the aggregation expression tables
> (after String Operators); Group Accumulators and remaining operator tables
> are upstream MongoDB-compatible and summarized below.

## 1. Handlers

If you like to support a file format in order to create a preview thumbnail and
extract metadata, you write a new handler of that particular file type as
revealed via the `mime` and/or the file extension.

## 1.1. Triggers

### 1.1.1. System Triggers

**Non-Item Triggers**

*   `init`: initialization of MetaFS volume at the moment of mounting
*   `fsck`: `mfsck` or `metabusy fsck` called
*   `fsinfo`: `mfsinfo` or `metabusy fsinfo` called
*   `format`: `metabusy format` called

**Item Related Triggers**

*   `open` / `close`: opening an item for reading, closing it again (no change of content)
*   `create & change`: create or change an item (altering content)
*   `update`: end of change or update
*   `delete` / `undelete` / `purge`: delete, undelete, or purge entirely
*   `meta`: metadata was altered
*   `mkdir`: creating new directory
*   `import` / `export` from or to a volume (e.g. via `marc` archiving)

### 1.1.2. Non-Item Triggers

*   `init` — Input: `$arg->{type}`; Output: none. Good to use in a handler in
    order to initialize local data.
*   `fsck` — Input: `$arg->{type}`; Output: structured data. Perform
    consistency checking, report errors.
*   `fsinfo` — Input: `$arg->{type}`; Output: structured data. Report handler
    information, avoid spamming the user with useless data.
*   `format` — Input: `$arg->{type}`; Output: none. Cleanup all data not stored
    in the metadata database, e.g. files your handler may have written.

### 1.1.3. Item Triggers

*   `open` trigger: item is about to be opened for reading, no alteration
    intended. Input: `$arg->{uid}`, `$arg->{type}`; Output: none.
*   `close` trigger: item has been read but not altered.
*   `create` trigger: a new item is about to be created, the UID is known, the
    content isn't known yet.
*   `change` trigger: an existing item is about to be changed, the content
    isn't known yet.
*   `update` trigger: item's content was changed or updated, the content is
    finalized.
*   `delete` trigger: item is about to be deleted; if "trash" in `metafs.conf`
    is enabled, it will still reside in the trash until actually purged.
*   `undelete` trigger: item formerly resided in the trash and is put back into
    the live set of items, can be treated alike `update` trigger.
*   `purge` trigger: item is actually discharged or purged entirely.
*   `mkdir` trigger: a new folder was created, the item doesn't reference any
    content but just a folder item.
*   `meta` trigger: metadata of an item was altered, either by user or another
    handler. Input additionally `$arg->{keys}`: reference to an array which
    contains all the keys in dot-notation which are altered, e.g.
    `[ 'name', 'image.width', 'image.height' ]`. Caution: avoid trigger loops.
*   `import` trigger: item just has been imported into the volume, e.g. by
    `marc x`.
*   `export` trigger: item is about to be exported, e.g. by `marc c`.

### 1.1.4. Custom Triggers

You can invent your own trigger, keep lowercase and non-special character
notion, e.g. [a-z_0-9], and define the trigger in `metafs.conf`. A good
example is `handlers/snapshot` which uses `mksnap` custom trigger.

## 1.2. Writing Handlers

Global variables available to handlers:

*   `$conf` contains all configurations (from conf/metafs.conf and all other
    conf/*), e.g. `$conf->{myhandler}->{...}` <= conf/myhandler.conf (JSON)
*   `$db` current database connection of the default volume
*   `$fs` current filesystem information

Caution: avoid to store any absolute paths — the current working directory
(CWD) the handler is running in is `$fs->{path}`, e.g.
`/var/lib/metafs/volume/alpha` for a volume named "alpha" — because absolute
paths in the metadata make it impossible to rename volumes or copy them.
Avoid storing data outside of the volume specific namespace
(`metafs_{volume}`) as it won't be backuped or restored.

## 1.3. Connect Handlers

Connect handlers to trigger events and optionally also to specific MIME types
in `metafs.conf`:

```json
{
   "image": {
      "triggers": {
         "update": { "mime": [ "image/*", "application/pdf" ], "priority": 6, "nice": 10 },
         "delete": { "mime": [ "image/*", "application/pdf" ], "priority": 6, "nice": 10 }
      }
   },
   "video": {
      "triggers": {
         "update": { "mime": [ "application/ogg", "video/*" ], "priority": 6, "nice": 10 },
         "delete": { "mime": [ "application/ogg", "video/*" ], "priority": 6, "nice": 10 }
      }
   },
   "audio": {
      "triggers": {
         "update": { "mime": "audio/*", "priority": 6 }
      }
   }
}
```

## 1.4. Handler Execution

There are 3 modes of handler execution:

*   `sync`: synchronous, be aware: a handler might block the fs operation
*   `async`: asynchronous, a separate process (fork) is started, be aware: it
    might create a lot of processes and cause overhead
*   `queue`: this is **default**, the execution will be queued and processed
    asynchronous but just in one process

In case of queue you can define individually:

*   `priority`: by default it's 1
*   `nice`: by default it's 5

`async` should be avoided; `sync` should be fast and 100% reliable (no complex
tasks) which would stall the entire file system or worse, take it down.

## 1.5. Dedicated Handler Configuration

In `conf/metafs.conf` you can define your own trigger (e.g. `"myhandler": { }`),
yet handler specific settings you can place to `conf/myhandler.conf` which are
mapped to `$conf->{myhandler}->{etc}`:

```json
{
   "type": "mytype",
   "list": [ 1, 2, 3 ],
   "object": { "sub1": "me" },
   "types": {
      "myhandler": {
         "name": "string",
         "mytime": "date",
         "duration": "time",
         "distance": "number"
      }
   },
   "units": {
      "myhandler": {
         "distance": "m"
      }
   }
}
```

`types` defines the type of data (`string`,`number`,`date`,`time`, etc), and
are important in conjunction with `mfind` and `mmeta`; `units` defines the
units of data, e.g. `'m'` for meter, or `'deg'` for degrees.

## 2. Web GUI (summary)

*   MetaFS REST provides a layer of functionality to the MetaFS core, it does
    not access the FUSE mounted disk, but the volume direct (Item.pm,
    Trigger.pm, NoSQL.pm etc).
*   Firefox OS App & Chrome App: (coming soon)

## 3. Query & Aggregation Framework

The MongoDB Query Language and MongoDB Aggregation Pipeline compatible
functionality is available within the MetaFS framework — in the core and at GUI
level (JavaScript) — regardless if MongoDB, PostgreSQL or IndexDB is being used
as backend database.

## 3.1. Query

Query is an object-based data structure (recursive key/value) which represents
a query:

```json
{
   "name": "test"
}
```

or a more complex query:

```json
{
   "$and": [
      { "name": { "$regex": "test", "$options": "i" } },
      { "image.width": { "$gt": 1000 } }
   ]
}
```

## 4. Query Operations

| Function | Supported | Operand |
|----------|-----------|---------|
| $eq | ✔ | literal e.g. `a: { '$eq': 100 }` or simply `a: 'test'` |
| $gt | ✔ | literal |
| $gte | ✔ | literal |
| $lt | ✔ | literal |
| $lte | ✔ | literal |
| $ne | ✔ | literal |
| $or | ✔ | array of operations |
| $and | ✔ | array of operations |
| $not | ✔ | object with operation(s) |
| $nor | ✔ | array of operations |
| $exists | ✔ | literal, 0 = does not exist, 1 = does exist |
| $regex | ✔ | e.g. `a: { '$regex': 'test', '$options': 'i' }` |

Every query must be an object (`{ .. }`).

## 5. Aggregation Pipeline

The aggregation pipeline is an array of stages: `[ <stage1>, <stage2>, ... ]`,
whereas each stage is an object by itself.

Supported stages: `$project`, `$match`, `$limit`, `$skip`, `$unwind`, `$group`,
`$sample`, `$sort`.

Example:

```json
[
   { "$match": { "parent": "1234" } },
   { "$project": { "tags": 1 } },
   { "$unwind": "$tags" },
   { "$group": { "_id": "$tags", "count": { "$sum": 1 } } },
   { "$sort": { "count": -1 } }
]
```

Results:

```json
[
   { "_id": "sun", "count": 100 },
   { "_id": "moon", "count": 63 },
   { "_id": "mars", "count": 14 }
]
```

Recommendation: In order to take advantage of the aggregation use `$match` as
the first stage, then regardless of backend your aggregation will perform
fast. If the first aggregation stage is not a `$match`-stage, for non-MongoDB
aggregation all entries are retrieved and in memory aggregated which poses an
immense memory demand for large MetaFS deployments.

### 5.2. Expressions

*   **Boolean/Logical**: `$and`, `$or`, `$not` (arrays of expressions)
*   **Comparison**: `$cmp`, `$eq`, `$gt`, `$gte`, `$lt`, `$lte`, `$ne` (array of
    2 expressions; results -1/0/1 for cmp, true/false/undefined otherwise)
*   **Arithmetic**: `$abs`, `$add`, `$ceil`, `$divide`, `$exp`, `$floor`,
    `$ln`, `$log`, `$log10`, `$mod`, `$multiply`, `$pow`, `$sqrt`, `$subtract`,
    `$trunc`
*   **String**: `$concat`, `$substr`, `$toLower`, `$toUpper` (and further
    MongoDB-compatible string operators)
*   **Array / Variable / Literal / Date / Conditional operators and Group
    Accumulators** (`$sum`, `$avg`, `$min`, `$max`, `$push`, `$addToSet`, …):
    MongoDB 3.2 compatible, as implemented upstream in Aggregate.pm /
    Aggregate.js.
