# MetaFS::Cloud (extracted)

> Extracted from https://metafs.org/cloud.html — CC BY-SA 3.0, René K. Müller (2013–2019)

NOTE: This API is subject to changes until version 1.0 is declared.

MetaFS::Cloud is a platform to enable cloud-based computing (REST API) of
services such as computation intensive tasks like semantic text, image, audio
or video analysis, for large deployments of MetaFS infrastructure where the
clients relay some of the analysis to a private cloud infrastructure.

## Configuration

Define the cloud facility for server (metafs-cloud) and/or client (metafs + its
handlers):

```json
{
   "server": {
      "apiKeyRequired": 1,
      "access": "192.168.2.0/24",
      "port": 20840,
      "ssl": 1,
      "services": {
         "ping": { },
         "sentiments": { },
         "topics": { },
         "entities": { },
         "music": { },
         "faces": {
            "train": {
               "access": "192.168.0.0/24"
            }
         }
      }
   }
}
```

Notes (upstream):

*   if `apiKeyRequired` is enabled, the keys collection is opened to look up
    `key`
*   `access` allows an IP range (`"192.168.2.0/24"`), `"0.0.0.0/0"` or `"*"` to
    allow all
*   `port`: default port 20840
*   `ssl`: 0 (default) = off, 1 = on

## API Keys

```
% metafs-cloud listkeys
2a7bd133ae9350ddfc4ca6dd241d1cd8-57432098-de67e3 (created 2016/05/21 07:36:58.000)
3 requests total
1 keys
```

Delete API Keys via `metafs-cloud` as well.

## Service invocation

Services are invoked via HTTP POST (multipart), e.g. the `music` service:

```
% curl -H "Content-Type: application/json" -F key=yourAPIKey \
  -F [email protected] http://localhost:20840/music
```

returning analysis results as JSON (lowlevel audio features: average loudness,
barkbands statistics, metadata like codec/bit rate/length, replay gain etc).

## Purpose

Clients (MetaFS handlers) relay computation intensive analysis (semantic text,
image, audio, video) to the cloud service; access control via API keys and IP
ranges; SSL optional.
