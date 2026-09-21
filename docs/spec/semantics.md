# MetaFS Semantics (extracted)

> Extracted from https://metafs.org/semantics.html — CC BY-SA 3.0, René K. Müller (2013–2019).
> NOTE: the upstream page is 40+ pages; this extraction covers the Introduction
> and the Text Feeds (Locations, Entities, Timings, Quantities, Sentiments,
> Topics, Anything) and the structure of Audio/Image/Video feeds. Later
> sections (Image Feeds details: OCR, Faces, Objects, ImageTags, Caption,
> DenseCaption; Video Feeds: Scenes) are summarized.

## 1. Introduction

Semantics in MetaFS is like the 3rd layer in the file system stack:

1.  **Data:** the actual raw data, various file formats, not necessarily human
    readable (e.g. compressed)
2.  **Metadata:** data about the raw content, data about data, structure data,
    machine & human readable
3.  **Semantics:** interpreted data from the raw data and metadata, usually
    human readable, preferable machine readable too

For example, a text was written in United Kingdom in 2001, describing events in
ancient India, e.g. 500BC. The metadata might contain the author, the
publisher, the date it was written, released and when it was included in the
filesystem. The semantics is about the actual content, the description of
events in 500BC in India, which might even allow one to conclude the
coordinates of the locations, entities like persons, tribes, cultures involved:
**who, what, when, where**.

## 2. Semantic Feeds

The semantic feeds are coming from various sources from within the MetaFS
framework. In `semantics/*` reside the feed receivers which process the stream
of texts from `MetaFS::Semantics`:

*   `locations`: filter out locations, store it in `semantics.locations`
*   `timings`: extract time/date information, store it in `semantics.timings`
*   `entities`: recognize entities, store it in `semantics.entities`
*   `quantities`: recognize quantities of any kind, store it in `semantics.quantities`
*   `sentiments`: determine the sentiments, store it in `semantics.sentiments`
*   `topics`: determine topics mentioned, store it in `semantics.topics` and `topics`
*   `anything`: anything else, stores it in `semantics.misc.*`

and the feeds are listed and enabled thereby in `conf/semantics.conf`.

Ideally a text is analyzed semantically in one go, e.g. for persons, dates,
locations — which goes into the direction to make content universally stored,
and able to translate into other human languages:

*   **who & what**: entities and objects
*   **when**: time scale
*   **where**: location
*   **how many**: quantities

## 2.1.1. Locations

By default Geonames, a geographical database, is integrated in MetaFS, which
allows:

1.  location name to GPS coordinate and
2.  GPS coordinate to location name

mapping, which is performed by `mfind` and `mls` and `-g` switch, as well the
`handlers/location` and `semantics/locations`.

**Metadata**:

*   `location`:
    *   `body`, planetary body, e.g. "Earth", or "Moon" or "Mars"
    *   `elevation`, elevation in meters above sea level
    *   `lat`, latitude in degrees, e.g. `47.15261`
    *   `long`, longitude in degrees, e.g. `8.509180`

Optional: `city`, `country` (two letter abbreviation, e.g. "GB", or "US").

## 2.1.2. Entities

Determine which individual or person, organization, company, state or country
is involved, also known as named entity (NE). **Status**: beta. **Languages**:
any.

**Metadata**:

*   `semantics.entities`:
    *   `individual`: array of objects each listing individuals, first mention
        has highest count of mention
    *   `organization`: array of objects each listing organization
    *   `company`: array of objects each listing company
*   `text.entities` & `entities`: contains an array with the entities, ordered
    by count of mention

An entity object has following base keys:

*   `name`: full qualified name (abbreviations traced down to the full name,
    e.g. "UN" -> "United Nations")
*   `type`: one of `individual`, `organization`, `company`
*   `count`: count of mentions
*   `source`: source of the information

For `individual` you may encounter additional keys: `birthDate`, `birthPlace`,
`deathDate`, `deathPlace`, `description` (object with `lan` and `value`),
`subtype` (array of types), `givenName`, `surName`.

## 2.1.3. Timings

**Status**: beta. **Languages**: english, german, french, italian.

**Metadata**:

*   `semantics.timings` is an array which contains individual timings:
    *   `day, month, year`: actual numeric date
    *   `time`: determined time in UNIX epoch (seconds since 1970/01/01,
        negative number earlier time)
    *   `margin`: in seconds
    *   `quality`: quality of correctness: 0 = uncertain, 1 = reliable, >1
        very certain

Example: `semantics.timings.year:2005` and
`mfind semantics.timings.year:10000BC mammoths` are searchable.

## 2.1.4. Quantities

**Status**: beta. **Languages**: english.

**Metadata**:

*   `semantics.quantities` is an array which contains individual quantities:
    *   `quantity`, actual amount
    *   `unit`, what unit was recognized (common metric & american unit measurements)
    *   `kind`, if unit wasn't recognized, the kind of quantity is guessed here
    *   `type`, what kind of number it is, e.g. `mass`, `distance` etc
    *   `quality`, quality of correctness
    *   `margin`, is the range `quantity` +/- `margin`
    *   `percent`: if number was in percent, e.g. `25%` then `percent: 25` and
        `quantity: 0.25`

## 2.1.5. Sentiments

Determine the sentiment of the text: positive, negative, neutral or none.
**Status**: beta. **Languages**: english, german.

**Metadata**:

*   `semantics.sentiments`:
    *   `polarity`:
        *   `conclusion`: `positive`, `negative`, `neutral` (too close to call) or none
        *   `summary`: in percentage (-100% .. 100%), computational summary
    *   `positive`, `negative`, `negation`, `inverse`, `intellectual`,
        `analytical`, `emotional`, `affirmative`, `poetic`, `shallow`,
        `vulgar`: in percentage (0 .. 100%)
    *   `_quality`: in percentage, gives an idea of how good the sentiment
        conclusion is
    *   `_stats`: absolute numbers: `_all` (total checked words), `_match`
        (words determined to have sentiments)

## 2.1.6. Topics

Determine the topics which are covered in the text. The implementation uses a
hierarchical lexicon of words and topics (e.g. science > physics >
astrophysics > dark matter), about ~600 topics in 2-3 layers. **Status**:
beta. **Languages**: full: english, german; partial: french, italian, japanese,
chinese.

**Metadata**:

*   `semantics.topics`: values normalized (the highest is 1.0, others scaled
    accordingly), plus `semantics.topics._stats` (`all`, `match`)
*   `text.topics` gets an array of the topics which reach 10% at least

## 2.1.7. Anything (Else)

Determine anything else possible which is covered in the text:

*   email addresses (e.g. `me@test.com`)
*   phone numbers (e.g, `(605) 134 124 4565`)
*   URIs/URLs or web links (e.g. `www.test.com`, `http://www.test.com`)
*   Internet domain names (e.g. `test.com`)
*   IPv4 addresses (e.g. `192.168.2.1`) and IPv4 networks (e.g. `192.168.2.0/24`)
*   IPv6 addresses

Covered by `semantics/anything`; **Status**: alpha; **Languages**: any.

**Metadata**: `semantics.misc.domain`, `semantics.misc.email`,
`semantics.misc.ipv4`, `semantics.misc.ipv4-net`, … (arrays)

## 2.2–2.4. Audio / Image / Video Feeds (summary)

*   **Audio**: music feed (Essentia-style low-level audio analysis: loudness,
    codec, length, replay gain etc exposed via `music.*` services)
*   **Image**: OCR, Faces, Objects, ImageTags, Caption, DenseCaption —
    computation intensive services distributed via MetaFS::Cloud (REST API),
    results stored as `semantics.*` metadata
*   **Video**: Scenes analysis

## 3. Next Steps (summary)

Deeper integration of Wikidata.org, DBpedia.org and Geonames.org for locations
and entities, better accuracy of the semantic feeds, and faces/objects
recognition as cloud services.
