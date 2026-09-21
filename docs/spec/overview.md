# MetaFS.org: Overview

> Extracted from https://metafs.org/ — CC BY-SA 3.0, René K. Müller (2013–2019)

MetaFS is a metadata focused file system which has:

*   free definable metadata for each item
*   all metadata is fully indexed
*   full text indexing & search on the fly
*   automatic extraction of metadata from texts, images, audio and video

In essence the entire content of common file formats is analyzed and properly
indexed, permitting **instant flexible views** of your data, making many third
party programs obsolete.

A "Proof of Concept" has been implemented for **Linux** (Ubuntu) providing a
UNIX file system interface for test purposes.

Notes:

1.  the current "Proof of Concept" implementation only the most significant 64
    keys are indexed, but all metadata is searchable; MetaFS **beta** lifts this
    limit.
