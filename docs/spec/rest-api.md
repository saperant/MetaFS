# MetaFS REST API (extracted)

> Extracted from https://metafs.org/rest.html — CC BY-SA 3.0, René K. Müller (2013–2019).
> THIS IS A PRELIMINARY DOCUMENT — VERSION: PRELIMINARY (2016/11/03).
> NOTE: This API is subject to changes until version 1.0 is declared.

## 1. Introduction

`metafs-rest` is a standalone program which provides HTTP-based REST API, and
it's launched at boot time with `/etc/init.d/metafs-rest start`.

All communication works via HTTP GET for now, later also POST, DELETE.

By default the response header includes `Content-type: application/json`, and
contains a JSON object:

```json
{
   "status": 0,
   "results": [ ],
   "server": {
      "uptime": 2663.21237,
      "version": "MetaFS-REST 0.1.5"
   }
}
```

unless you access the content direct (see below with more details).

## 2. Volumes

Get list of volumes in MetaFS:

```
GET http://localhost:21080/
```

Response:

```json
{
   "status": 0,
   "results": [
      "alpha",
      "beta"
   ],
   "server": {
      "uptime": 2664.323588,
      "version": "MetaFS-REST 0.1.5"
   }
}
```

*   `status`: 0 = OK, non-zero = problem
*   `results`: array with result(s)

### 2.1. Datasets

A volume contains various datasets and can be referenced as such:
`GET http://host:21080/{volume}/{dataset}`. You can query the datasets via
`GET http://host:21080/{volume}/`:

```json
{
   "status": 0,
   "results": [
      "items",
      "triggers",
      "fs",
      "versions"
   ]
}
```

### 2.1.1. Primary Datasets

*   `items`: the actual items in the volume
*   `fs`: filesystem information, like mount point and creation time etc

### 2.1.2. Secondary Datasets

*   `triggers`: current trigger queue
*   `statistics`: handler related statistics
*   etc

### Examples

```
http://localhost:21080/alpha/items
```

which will list all items in a volume named "alpha".

## 3. Filtering

You can filter the set of entries by different filters:
`http://host:21080/{volume}/{dataset}?filter`, whereas the filter is composed
as stringified JSON object.

### 3.1. Find

Finding items:

```
{"find":{<key>: <match>}, ... }                    # simple key value matching (logical AND)
{"find":{<key>: { <qualifier>: <value> }, ... }    # complex query/find
```

whereas the `key` is the key, e.g. `name` or also `image.pixels`, special keys
are:

*   `location`: either define `city` (and optionally `country`, plus
    `dist` in meters, default 10km) or `lat` & `long` to find items; the
    server resolves cities via the Geonames lookup and matches with the
    `$near` (haversine distance) operator
*   `fts`: define the word which should be searched for in the full text
    index/search (fts)

qualifiers:

*   `$gt` greater than, `$gte` greater or equal than
*   `$lt` less than, `$lte` less than or equal
*   `$not`, `$ne` not equal, `$eq` equal
*   `$distinct` distinct/unique values

By default the MongoDB Query Language (MQL) is supported plus extended
`$distinct` which returns count as well.

Examples:

```
http://localhost:21080/alpha/items?{"find":{"name":"AA.txt"}}
http://localhost:21080/alpha/items?{"find":{"location":{"city":"Zurich"}}}
http://localhost:21080/alpha/items?{"find":{"fts":"mahabharata"}}
http://localhost:21080/alpha/items?{"find":{"image.width":{"$gte":500,"$lte":1000}}}
http://localhost:21080/alpha/items?{"find":{"tags":{"$distinct":1}}}
```

giving for `$distinct`:

```json
"results": [
   { "tags": "red", "count": 22 },
   { "tags": "blue", "count": 18 }
]
```

### 3.2. Sort

```
{"sort":{<key>: dir}}
```

whereas `dir` is either `-1` (descending order) or `1` (ascending order,
default). Example:

```
http://localhost:21080/alpha/items?{"find":{"name":"AA.txt"},"sort":{"utime":-1}}
```

### 3.3. Limit

```
{"limit":<count>}
```

### 3.4. Skip

```
{"skip":<count>}
```

The combination of `limit` and `skip` allows nice pagination: 1-10, 11-20,
21-30 etc.

### 3.5. Count

Count actual hits regardless of `limit`:

```
{"count":0|1}
```

gives:

```json
{
   "count": 192,
   "results": [ ],
   "server": { }
}
```

### 3.6. Combination of Filtering

You can combine `find`, `sort`, `limit` and `skip`, such as:

```
http://localhost:21080/alpha/items?{"find":{"name":"README.md"}}
http://localhost:21080/alpha/items?{"sort":{"utime":-1}}
http://localhost:21080/alpha/items?{"sort":{"utime":-1},"skip":200,"limit":50}
```

## 4. Content Access

You can access the actual content via
`http://host:21080/{volume}/{path}/..` which gives direct access to
`/var/lib/metafs/volumes/{volume}/{path}/..`.

Access content of an item:

```
http://localhost:21080/alpha/files/20/91/80c98a48ad36ec29748eb84b72b7a6c4db9d93041ed8f1344bc2453c692b
```

The thumbnail of the same item, as referenced in `thumb.src` (the flat
uid form is also accepted; thumbnails are generated on write and
lazily on first request):

```
http://localhost:21080/alpha/thumb/20/91/80c98a48ad36ec29748eb84b72b7a6c4db9d93041ed8f1344bc2453c692b
http://localhost:21080/alpha/thumb/80c98a48ad36ec29748eb84b72b7a6c4db9d93041ed8f1344bc2453c692b
```

A gallery listing (image items with `thumb.*` refs, newest first):

```
http://localhost:21080/alpha/gallery?limit=50
```

## 5. Authentication

Currently the API does not provide any authentication, only local access
(localhost) is available.

## 6. Updates

*   2016/11/03: 0.7.5: `find` supporting MongoDB Query Language + MetaFS
    Extension regardless of actual backend
*   2015/05/08: 0.4.10: `count` and `$distinct`.
*   2015/02/09: 0.4.6: location & fts supported too (rkm)

**Authors**: rkm: René K. Müller
