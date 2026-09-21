# MetaFS.org: About

> Extracted from https://metafs.org/about.html — CC BY-SA 3.0, René K. Müller (2013–2019)

## Motivation

*   Why can't I add metadata by myself, and remains properly attached and not
    lost when I change the filename?
*   Why can't I find a document based on its actual content by default?
*   Why can't I find photos which show a particular person or object?

…because the ordinary filesystem doesn't know what kind of data it has, it's
ignorant to the way users view their data.

## Content awareness

MetaFS is aware of the content, starting with the basics such as the MIME-type,
and all kinds of additional metadata which are either extracted from internal
MetaFS-handlers or are manually added by you, e.g. such as tags, keywords, or
ratings. Instead of using countless programs handling a particular content,
which scans the filesystem for updates, create previews, know about the content
and make it available, MetaFS is aware of many file formats and therefore the
content; and if you want a new format covered, write your own handler to
extract metadata automatically.

A set of handlers extract metadata from common file formats automatically,
like from

*   texts such as amount of unique words, amount of pages in a PDF etc
*   image such as size, colors, possible GPS coordinates of photos etc
*   audio such as song title, artist, album name etc and
*   video such as duration, resolution (e.g. 720p) and encoding etc

and so you can sort accordingly having "flexible views".

## No topological constraints

MetaFS isn't a typical hierarchical filesystem as it has no topological
constraints, and the hierarchical filesystem appearance is one view of many
views of a dataset.

## Archiving (marc)

The MetaFS Archive format (marc) is introduced which allows to archive and
backup your metadata enriched data on any media outside of the MetaFS realm —
never again lose crucial metadata of your data.

## Big Data on the local filesystem

MetaFS aims to bring "Big Data" solutions to the local filesystem, where all
data resides already and does not need to be fed separately into a database to
become easy searchable, sorted or analyzed.

## Semantic integration

Wikidata.org integration, using for auto translate and term classifications.
The main idea is to have all possible metadata and semantic clues (objects like
persons, dates, locations, and perhaps later also relations and history of
actions in relations of objects) to visualize them and find relations otherwise
hidden.
