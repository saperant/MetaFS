#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/extractors/BuiltInAudioFormats.hpp"
#include "adapters/extractors/BuiltInExtractors.hpp"
#include "adapters/geo/GeonamesLookup.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/entities/Item.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/ExtractionService.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <vector>

#ifdef METAFS_HAVE_ZLIB
#include <zlib.h>
#endif

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'e', 'x', 't', 'r', 'a', 'c', 't', 'X',
                          'X', 'X', 'X', 'X', 'X', '\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

AuthContext adminCtx() {
    AuthContext ctx;
    ctx.username = "admin";
    ctx.isAdmin = true;
    return ctx;
}

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    std::shared_ptr<ExtractionService> extraction;
    Fixture() : root(mkTempDir()) {
        sqlite = std::make_shared<db::SqliteDatabase>(root + "/test.db");
        storage = std::make_shared<storage::LocalStorage>(root + "/store");
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        extraction = std::make_shared<ExtractionService>(sqlite, storage);
        for (auto& ex : extract::makeBuiltInExtractors())
            extraction->registerExtractor(ex);
        for (auto& ex : extract::makeAudioFormatExtractors())
            extraction->registerExtractor(ex);
        access->setExtractionService(extraction);
        access->volumeCreate(adminCtx(), "v");
    }
    Json put(const std::string& name, const std::vector<uint8_t>& data,
             const std::string& mime) {
        return access->itemPut(adminCtx(), "v", "0", name, data.data(),
                               static_cast<int64_t>(data.size()), mime);
    }
};

std::vector<uint8_t> pngBytes(int width, int height) {
    std::vector<uint8_t> d{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
                           // IHDR length + type
                           0x00, 0x00, 0x00, 0x0D, 'I', 'H', 'D', 'R'};
    auto be32 = [&](int v) {
        d.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
        d.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        d.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        d.push_back(static_cast<uint8_t>(v & 0xFF));
    };
    be32(width);
    be32(height);
    d.push_back(8);   // bit depth
    d.push_back(6);   // color type
    d.push_back(0);   // compression
    d.push_back(0);   // filter
    d.push_back(0);   // interlace
    return d;
}

std::vector<uint8_t> gifBytes(int width, int height) {
    return {'G', 'I', 'F', '8', '9', 'a',
            static_cast<uint8_t>(width & 0xFF),
            static_cast<uint8_t>((width >> 8) & 0xFF),
            static_cast<uint8_t>(height & 0xFF),
            static_cast<uint8_t>((height >> 8) & 0xFF)};
}

std::vector<uint8_t> jpegBytes(int width, int height) {
    std::vector<uint8_t> d{0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x07, 'J', 'F',
                           'I', 'F', 0x00};
    d.push_back(0xFF);
    d.push_back(0xC0);        // SOF0
    d.push_back(0x00);
    d.push_back(0x0B);        // length 11 (8 + 3 * 1 component)
    d.push_back(0x08);        // precision
    d.push_back(static_cast<uint8_t>((height >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(height & 0xFF));
    d.push_back(static_cast<uint8_t>((width >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(width & 0xFF));
    d.push_back(0x01);        // components
    d.push_back(0x01); d.push_back(0x11); d.push_back(0x00);
    d.push_back(0xFF);
    d.push_back(0xD9);        // EOI
    return d;
}

std::vector<uint8_t> exifJpegBytes(int width, int height, int orientation,
                                   const std::string& dateTime,
                                   bool littleEndian = true) {
    std::vector<uint8_t> exif{'E', 'x', 'i', 'f', 0, 0};
    auto put16 = [&](int v) {
        if (littleEndian) {
            exif.push_back(static_cast<uint8_t>(v & 0xFF));
            exif.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        } else {
            exif.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            exif.push_back(static_cast<uint8_t>(v & 0xFF));
        }
    };
    auto put32 = [&](uint32_t v) {
        if (littleEndian) {
            for (int i = 0; i < 4; ++i)
                exif.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
        } else {
            for (int i = 3; i >= 0; --i)
                exif.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
        }
    };
    // TIFF header: 8 bytes; IFD0 with 2 entries, then Exif IFD with 1
    put16(littleEndian ? 0x4949 : 0x4D4D);
    put16(0x002A);
    put32(8);
    // IFD0 at offset 8: 2 entries (Orientation, ExifIFD pointer)
    put16(2);
    // entry 1: Orientation (0x0112), SHORT, 1, value inline
    // a SHORT value is left-justified in the 4-byte value field
    put16(0x0112); put16(3); put32(1); put16(orientation); put16(0);
    // entry 2: ExifIFD (0x8769), LONG, 1, offset = 38 (after next-IFD ptr)
    put16(0x8769); put16(4); put32(1); put32(38);
    put32(0);
    // Exif IFD at offset 34: 1 entry
    put16(1);
    // entry: DateTimeOriginal (0x9003), ASCII, 20, offset = 56
    put16(0x9003); put16(2); put32(20); put32(56);
    put32(0);
    // string data at offset 52
    std::string dt = dateTime;
    dt.resize(20, '\0');
    for (char c : dt) exif.push_back(static_cast<uint8_t>(c));

    std::vector<uint8_t> d{0xFF, 0xD8};
    size_t segLen = exif.size() + 2;
    d.push_back(0xFF); d.push_back(0xE1);
    d.push_back(static_cast<uint8_t>((segLen >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(segLen & 0xFF));
    d.insert(d.end(), exif.begin(), exif.end());
    d.push_back(0xFF); d.push_back(0xC0);
    d.push_back(0x00); d.push_back(0x0B);
    d.push_back(0x08);
    d.push_back(static_cast<uint8_t>((height >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(height & 0xFF));
    d.push_back(static_cast<uint8_t>((width >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(width & 0xFF));
    d.push_back(0x01);
    d.push_back(0x01); d.push_back(0x11); d.push_back(0x00);
    d.push_back(0xFF); d.push_back(0xD9);
    return d;
}

// A PNG carrying tEXt chunks (Title, Author, Description); CRCs are
// zeroed (the extractor does not check them).
std::vector<uint8_t> pngTextBytes(int width, int height) {
    std::vector<uint8_t> d{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    auto push = [&](const std::string& s) {
        for (char c : s) d.push_back(static_cast<uint8_t>(c));
    };
    auto chunk = [&](const std::string& type, const std::string& data) {
        uint32_t len = static_cast<uint32_t>(data.size());
        d.push_back(static_cast<uint8_t>((len >> 24) & 0xFF));
        d.push_back(static_cast<uint8_t>((len >> 16) & 0xFF));
        d.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        d.push_back(static_cast<uint8_t>(len & 0xFF));
        push(type);
        push(data);
        for (int i = 0; i < 4; ++i) d.push_back(0);  // CRC
    };
    std::string ihdr;
    auto be32 = [&](std::string& out, int v) {
        for (int i = 3; i >= 0; --i)
            out.push_back(static_cast<char>((v >> (i * 8)) & 0xFF));
    };
    be32(ihdr, width);
    be32(ihdr, height);
    ihdr.push_back(8);   // bit depth
    ihdr.push_back(6);   // color type
    ihdr.push_back(0);   // compression
    ihdr.push_back(0);   // filter
    ihdr.push_back(0);   // interlace
    chunk("IHDR", ihdr);
    auto kv = [](const std::string& k, const std::string& v) {
        std::string out = k;
        out.push_back('\0');
        out += v;
        return out;
    };
    chunk("tEXt", kv("Title", "Summer party"));
    chunk("tEXt", kv("Author", "Jane Doe"));
    chunk("tEXt", kv("Description", "Photos from the trip"));
    chunk("tEXt", kv("Comment", "ignored keyword"));
    chunk("IEND", "");
    return d;
}

#ifdef METAFS_HAVE_ZLIB
// PNG with zTXt (zlib Title) and iTXt (plain Author, compressed
// Description) chunks.
std::vector<uint8_t> pngCompressedTextBytes(int width, int height) {
    std::vector<uint8_t> d{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    auto push = [&](const std::string& s) {
        for (char c : s) d.push_back(static_cast<uint8_t>(c));
    };
    auto chunk = [&](const std::string& type, const std::string& data) {
        uint32_t len = static_cast<uint32_t>(data.size());
        d.push_back(static_cast<uint8_t>((len >> 24) & 0xFF));
        d.push_back(static_cast<uint8_t>((len >> 16) & 0xFF));
        d.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        d.push_back(static_cast<uint8_t>(len & 0xFF));
        push(type);
        push(data);
        for (int i = 0; i < 4; ++i) d.push_back(0);  // CRC
    };
    std::string ihdr;
    auto be32 = [&](std::string& out, int v) {
        for (int i = 3; i >= 0; --i)
            out.push_back(static_cast<char>((v >> (i * 8)) & 0xFF));
    };
    be32(ihdr, width);
    be32(ihdr, height);
    ihdr.push_back(8);
    ihdr.push_back(6);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    chunk("IHDR", ihdr);
    auto zlibCompress = [](const std::string& in) {
        std::string out;
        out.resize(compressBound(static_cast<uLong>(in.size())));
        uLongf cap = static_cast<uLongf>(out.size());
        if (compress2(reinterpret_cast<Bytef*>(&out[0]), &cap,
                      reinterpret_cast<const Bytef*>(in.data()),
                      static_cast<uLong>(in.size()), Z_BEST_SPEED) != Z_OK)
            return std::string();
        out.resize(cap);
        return out;
    };
    // zTXt: keyword\0 compression_method(0) zlib-stream
    chunk("zTXt", std::string("Title") + '\0' + '\0' +
                      zlibCompress("Pool Party"));
    // iTXt plain: keyword\0 flag(0) method(0) lang\0 translated\0 text
    chunk("iTXt", std::string("Author") + '\0' + '\0' + '\0' + '\0' + '\0' +
                      "Jane Doe");
    // iTXt compressed: flag(1)
    chunk("iTXt", std::string("Description") + '\0' + '\1' + '\0' + '\0' +
                      '\0' + zlibCompress("compressed & fine"));
    chunk("IEND", "");
    return d;
}

// Raw DEFLATE stream (zip method 8 payload)
std::string rawDeflate(const std::string& in) {
    z_stream zs{};
    std::string out;
    if (deflateInit2(&zs, 1, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return "";
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data()));
    zs.avail_in = static_cast<uInt>(in.size());
    std::vector<char> buf(4096);
    int rc = Z_OK;
    do {
        zs.next_out = reinterpret_cast<Bytef*>(buf.data());
        zs.avail_out = static_cast<uInt>(buf.size());
        rc = deflate(&zs, Z_FINISH);
        out.append(buf.data(), buf.size() - zs.avail_out);
    } while (rc == Z_OK);
    deflateEnd(&zs);
    return out;
}

struct ZipEntry {
    std::string name;
    uint16_t method;
    std::string data;
    uint32_t crc;
    uint32_t usize;
    uint32_t offset;
};

void zipAdd(std::vector<uint8_t>& out, std::vector<ZipEntry>& entries,
            const std::string& name, const std::string& content,
            bool deflate) {
    ZipEntry e;
    e.name = name;
    e.method = deflate ? 8 : 0;
    e.data = deflate ? rawDeflate(content) : content;
    e.usize = static_cast<uint32_t>(content.size());
    e.crc = static_cast<uint32_t>(
        crc32(0, reinterpret_cast<const Bytef*>(content.data()),
              static_cast<uInt>(content.size())));
    e.offset = static_cast<uint32_t>(out.size());
    entries.push_back(e);
    auto le16 = [&](uint16_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto le32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i)
            out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    out.push_back('P');
    out.push_back('K');
    out.push_back(3);
    out.push_back(4);
    le16(20);
    le16(0);
    le16(e.method);
    le16(0);
    le16(0);
    le32(e.crc);
    le32(static_cast<uint32_t>(e.data.size()));
    le32(e.usize);
    le16(static_cast<uint16_t>(name.size()));
    le16(0);
    for (char c : name) out.push_back(static_cast<uint8_t>(c));
    out.insert(out.end(), e.data.begin(), e.data.end());
}

void zipFinish(std::vector<uint8_t>& out,
               const std::vector<ZipEntry>& entries) {
    auto le16 = [&](uint16_t v) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto le32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i)
            out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    size_t cdStart = out.size();
    for (const auto& e : entries) {
        out.push_back('P');
        out.push_back('K');
        out.push_back(1);
        out.push_back(2);
        le16(20);  // version made by
        le16(20);  // version needed
        le16(0);   // flags
        le16(e.method);
        le16(0);   // mod time
        le16(0);   // mod date
        le32(e.crc);
        le32(static_cast<uint32_t>(e.data.size()));
        le32(e.usize);
        le16(static_cast<uint16_t>(e.name.size()));
        le16(0);
        le16(0);
        le16(0);
        le16(0);
        le32(0);
        le32(e.offset);
        for (char c : e.name) out.push_back(static_cast<uint8_t>(c));
    }
    size_t cdSize = out.size() - cdStart;
    out.push_back('P');
    out.push_back('K');
    out.push_back(5);
    out.push_back(6);
    le16(0);
    le16(0);
    le16(static_cast<uint16_t>(entries.size()));
    le16(static_cast<uint16_t>(entries.size()));
    le32(static_cast<uint32_t>(cdSize));
    le32(static_cast<uint32_t>(cdStart));
    le16(0);
}

// A .docx with deflated core properties
std::vector<uint8_t> docxBytes() {
    std::string core =
        "<?xml version=\"1.0\"?>"
        "<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/"
        "package/2006/metadata/core-properties\""
        " xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>Thesis Draft</dc:title>"
        "<dc:creator>Jane Doe</dc:creator>"
        "<cp:lastModifiedBy>John Editor</cp:lastModifiedBy>"
        "<dc:subject>Renovation &amp; planning</dc:subject>"
        "<cp:keywords>thesis; metafs</cp:keywords>"
        "<dcterms:created xsi:type=\"dcterms:W3CDTF\">2024-05-01T10:00:00Z"
        "</dcterms:created>"
        "<dcterms:modified xsi:type=\"dcterms:W3CDTF\">2024-06-15T12:30:00Z"
        "</dcterms:modified>"
        "</cp:coreProperties>";
    std::vector<uint8_t> out;
    std::vector<ZipEntry> entries;
    zipAdd(out, entries, "[Content_Types].xml", "<Types/>", false);
    zipAdd(out, entries, "docProps/core.xml", core, true);
    zipFinish(out, entries);
    return out;
}

// An .odt with package metadata (meta.xml)
std::vector<uint8_t> odtBytes() {
    std::string meta =
        "<?xml version=\"1.0\"?>"
        "<office:document-meta xmlns:office=\"urn:oasis:names:tc:"
        "opendocument:xmlns:office:1.0\">"
        "<office:meta>"
        "<dc:title>Party Plan</dc:title>"
        "<dc:creator>Jane Doe</dc:creator>"
        "<dc:description>Guests &amp; supplies</dc:description>"
        "<meta:generator>MetaWriter/1.0</meta:generator>"
        "<meta:keyword>party</meta:keyword>"
        "<meta:keyword>summer</meta:keyword>"
        "<meta:creation-date>2024-05-01T10:00:00</meta:creation-date>"
        "<dc:date>2024-06-15T12:30:00</dc:date>"
        "</office:meta>"
        "</office:document-meta>";
    std::vector<uint8_t> out;
    std::vector<ZipEntry> entries;
    zipAdd(out, entries, "mimetype",
           "application/vnd.oasis.opendocument.text", false);
    zipAdd(out, entries, "meta.xml", meta, true);
    zipFinish(out, entries);
    return out;
}

// An .epub: container.xml points at the OPF in a subdirectory
std::vector<uint8_t> epubBytes() {
    std::string container =
        "<?xml version=\"1.0\"?>"
        "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:"
        "xmlns:container\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\""
        " media-type=\"application/oebps-package+xml\"/></rootfiles>"
        "</container>";
    std::string opf =
        "<?xml version=\"1.0\"?>"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\">"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
        "<dc:title>Summer Tales</dc:title>"
        "<dc:creator>Janne Kirjoittaja</dc:creator>"
        "<dc:publisher>North Press</dc:publisher>"
        "<dc:language>en</dc:language>"
        "<dc:description>Stories &amp; songs</dc:description>"
        "<dcterms:modified>2024-06-15T12:30:00Z</dcterms:modified>"
        "</metadata>"
        "</package>";
    std::vector<uint8_t> out;
    std::vector<ZipEntry> entries;
    zipAdd(out, entries, "mimetype", "application/epub+zip", false);
    zipAdd(out, entries, "META-INF/container.xml", container, false);
    zipAdd(out, entries, "OEBPS/content.opf", opf, true);
    zipFinish(out, entries);
    return out;
}
#endif  // METAFS_HAVE_ZLIB

// A minimal WebM: EBML header, Segment{Info{TimecodeScale, Duration,
// DateUTC}, Tracks{TrackEntry{PixelWidth, PixelHeight}}}
std::vector<uint8_t> webmBytes() {
    auto sizeVintInto = [](std::vector<uint8_t>& buf, size_t size) {
        if (size < 128) {
            buf.push_back(static_cast<uint8_t>(0x80 | size));
        } else {
            buf.push_back(static_cast<uint8_t>(0x40 | (size >> 8)));
            buf.push_back(static_cast<uint8_t>(size & 0xFF));
        }
    };
    auto elemInto = [&](std::vector<uint8_t>& buf,
                        std::initializer_list<uint8_t> id,
                        const std::vector<uint8_t>& body) {
        for (uint8_t b : id) buf.push_back(b);
        sizeVintInto(buf, body.size());
        buf.insert(buf.end(), body.begin(), body.end());
    };
    auto uintBody = [](uint64_t v, int bytes) {
        std::vector<uint8_t> body;
        for (int i = bytes - 1; i >= 0; --i)
            body.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
        return body;
    };
    // Info body: scale 1e6 ns, duration 10000 scale units (= 10 s as
    // float 0x461C4000), DateUTC for epoch 1700000000
    // (= (1700000000 - 978307200) s in ns since 2001-01-01)
    std::vector<uint8_t> info;
    elemInto(info, {0x2A, 0xD7, 0xB1}, uintBody(1000000, 3));
    elemInto(info, {0x44, 0x89}, {0x46, 0x1C, 0x40, 0x00});  // float 10000
    elemInto(info, {0x44, 0x61},
             uintBody(static_cast<uint64_t>(1700000000 - 978307200) *
                          1000000000ull,
                      8));
    std::vector<uint8_t> video;  // Video element inside TrackEntry
    elemInto(video, {0xB0}, uintBody(1280, 2));  // PixelWidth
    elemInto(video, {0xBA}, uintBody(720, 2));   // PixelHeight
    std::vector<uint8_t> trackEntry;
    elemInto(trackEntry, {0xE0}, video);
    std::vector<uint8_t> tracks;
    elemInto(tracks, {0xAE}, trackEntry);
    std::vector<uint8_t> segment;
    elemInto(segment, {0x15, 0x49, 0xA9, 0x66}, info);     // Info
    elemInto(segment, {0x16, 0x54, 0xAE, 0x6B}, tracks);    // Tracks
    std::vector<uint8_t> out;
    std::vector<uint8_t> doctype;
    for (char c : std::string("webm"))
        doctype.push_back(static_cast<uint8_t>(c));
    std::vector<uint8_t> ebml;
    elemInto(ebml, {0x42, 0x82}, doctype);  // DocType
    elemInto(out, {0x1A, 0x45, 0xDF, 0xA3}, ebml);       // EBML header
    elemInto(out, {0x18, 0x53, 0x80, 0x67}, segment);    // Segment
    return out;
}

// A JPEG carrying an XMP APP1 segment with Dublin Core fields.
std::vector<uint8_t> xmpJpegBytes() {
    std::string xmp =
        "<?xpacket begin='' id=''?><x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
        "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
        "<rdf:Description rdf:about=''>"
        "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Trip 2026</rdf:li></rdf:Alt></dc:title>"
        "<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">Road &amp; train</rdf:li></rdf:Alt></dc:description>"
        "<dc:creator><rdf:Seq><rdf:li>Jane Doe</rdf:li></rdf:Seq></dc:creator>"
        "</rdf:Description></rdf:RDF></x:xmpmeta><?xpacket end='w'?>";
    std::vector<uint8_t> d{0xFF, 0xD8};
    // the namespace is NUL-terminated in the segment
    std::string ns = "http://ns.adobe.com/xap/1.0/";
    ns.push_back('\0');
    size_t segLen = ns.size() + xmp.size() + 2;
    d.push_back(0xFF);
    d.push_back(0xE1);
    d.push_back(static_cast<uint8_t>((segLen >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(segLen & 0xFF));
    for (char c : ns) d.push_back(static_cast<uint8_t>(c));
    for (char c : xmp) d.push_back(static_cast<uint8_t>(c));
    // SOF0 so the dimension parser accepts the file
    d.push_back(0xFF); d.push_back(0xC0);
    d.push_back(0x00); d.push_back(0x0B);
    d.push_back(0x08);
    d.push_back(0x00); d.push_back(0xF0);
    d.push_back(0x01); d.push_back(0x40);
    d.push_back(0x01);
    d.push_back(0x01); d.push_back(0x11); d.push_back(0x00);
    d.push_back(0xFF); d.push_back(0xD9);
    return d;
}

// A minimal MP4: ftyp + moov{mvhd (10 s at 600 Hz), trak{tkhd 1280x720}}.
std::vector<uint8_t> mp4Bytes() {
    std::vector<uint8_t> out;
    auto be32 = [&](std::vector<uint8_t>& v, uint32_t val) {
        for (int i = 3; i >= 0; --i)
            v.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFF));
    };
    auto box = [&](const char* type, const std::vector<uint8_t>& body) {
        be32(out, 8 + static_cast<uint32_t>(body.size()));
        for (int i = 0; i < 4; ++i)
            out.push_back(static_cast<uint8_t>(type[i]));
        out.insert(out.end(), body.begin(), body.end());
    };

    // tkhd (v0 body): fixed layout, width/height as 16.16 fixed point
    std::vector<uint8_t> tkhd;
    auto tpush = [&](size_t n) {
        for (size_t i = 0; i < n; ++i) tkhd.push_back(0);
    };
    tkhd.push_back(0);  // version + flags
    tpush(3);
    be32(tkhd, 0);      // creation
    be32(tkhd, 0);      // modification
    be32(tkhd, 1);      // track id
    be32(tkhd, 0);      // reserved
    be32(tkhd, 6000);   // duration
    tpush(8 + 2 + 2 + 2 + 2 + 36);
    be32(tkhd, 1280u << 16);  // width
    be32(tkhd, 720u << 16);   // height

    // mvhd (v0 body): creation in QuickTime epoch seconds
    std::vector<uint8_t> mvhd;
    auto vpush = [&](size_t n) {
        for (size_t i = 0; i < n; ++i) mvhd.push_back(0);
    };
    mvhd.push_back(0);  // version + flags
    vpush(3);
    be32(mvhd, 4000000000u);  // creation
    be32(mvhd, 4000000000u);  // modification
    be32(mvhd, 600);          // timescale
    be32(mvhd, 6000);         // duration -> 10 s
    vpush(80 - 20);

    // ftyp
    std::vector<uint8_t> ftyp;
    for (char c : std::string("isom"))
        ftyp.push_back(static_cast<uint8_t>(c));
    for (int i = 0; i < 4; ++i) ftyp.push_back(0);
    for (char c : std::string("iso2"))
        ftyp.push_back(static_cast<uint8_t>(c));
    box("ftyp", ftyp);

    // moov = mvhd + trak{tkhd}; the swap lets box() build into a
    // temporary buffer
    std::vector<uint8_t> moovBody;
    std::swap(out, moovBody);
    box("mvhd", mvhd);
    std::vector<uint8_t> trakBody;
    std::swap(out, trakBody);
    box("tkhd", tkhd);
    std::swap(out, trakBody);
    box("trak", trakBody);
    std::swap(out, moovBody);
    box("moov", moovBody);
    return out;
}

// A JPEG with full EXIF: IFD0 (Make/Model/Software/Orientation, Exif
// and GPS IFD pointers), Exif IFD (ISO/ExposureTime/FNumber/
// FocalLength/DateTimeOriginal), GPS IFD (Vienna coordinates with
// altitude). All offsets are TIFF-relative, little-endian.
std::vector<uint8_t> fullExifJpegBytes() {
    std::vector<uint8_t> exif{'E', 'x', 'i', 'f', 0, 0};
    auto put16 = [&](uint16_t v) {
        exif.push_back(static_cast<uint8_t>(v & 0xFF));
        exif.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i)
            exif.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    };
    auto entry = [&](uint16_t tag, uint16_t type, uint32_t cnt,
                     uint32_t val) {
        put16(tag);
        put16(type);
        put32(cnt);
        put32(val);
    };
    auto ascii = [&](const std::string& s) {
        for (char c : s) exif.push_back(static_cast<uint8_t>(c));
        exif.push_back(0);
    };
    auto rational = [&](uint32_t num, uint32_t den) {
        put32(num);
        put32(den);
    };
    put16(0x4949);
    put16(0x002A);
    put32(8);
    // IFD0 at 8: 6 entries + next-IFD (0)
    put16(6);
    entry(0x010F, 2, 8, 86);     // Make -> "TestCam\0" at 86
    entry(0x0110, 2, 8, 94);     // Model -> "Model X\0" at 94
    entry(0x0131, 2, 5, 102);    // Software -> "v1.0\0" at 102
    entry(0x0112, 3, 1, 1);      // Orientation = 1 (inline)
    entry(0x8769, 4, 1, 108);    // Exif IFD at 108
    entry(0x8825, 4, 1, 218);    // GPS IFD at 218
    put32(0);
    ascii("TestCam");    // 86..94
    ascii("Model X");    // 94..102
    ascii("v1.0");       // 102..107
    exif.push_back(0);   // pad to 108
    // Exif IFD at 108: 5 entries + next
    put16(5);
    entry(0x8827, 3, 1, 200);    // ISO = 200 (inline)
    entry(0x829A, 5, 1, 174);    // ExposureTime at 174 (1/250 s)
    entry(0x829D, 5, 1, 182);    // FNumber at 182 (f/2.8)
    entry(0x920A, 5, 1, 190);    // FocalLength at 190 (50 mm)
    entry(0x9003, 2, 20, 198);   // DateTimeOriginal at 198
    put32(0);
    rational(1, 250);    // 174
    rational(28, 10);   // 182
    rational(50, 1);     // 190
    std::string dt = "2021:05:01 10:00:00";
    dt.resize(20, '\0');
    for (char c : dt) exif.push_back(static_cast<uint8_t>(c));  // 198..218
    // GPS IFD at 218: 6 entries + next
    put16(6);
    entry(0x0001, 2, 2, 'N');    // GPSLatitudeRef (inline)
    entry(0x0002, 5, 3, 296);    // GPSLatitude at 296
    entry(0x0003, 2, 2, 'E');   // GPSLongitudeRef (inline)
    entry(0x0004, 5, 3, 320);    // GPSLongitude at 320
    entry(0x0005, 1, 1, 0);     // GPSAltitudeRef = above sea (inline)
    entry(0x0006, 5, 1, 344);    // GPSAltitude at 344
    put32(0);
    rational(48, 1); rational(12, 1); rational(294, 10);  // 48 12' 29.4"
    rational(16, 1); rational(22, 1); rational(24, 1);   // 16 22' 24"
    rational(156, 1);                                     // altitude
    // wrap in a JPEG
    std::vector<uint8_t> d{0xFF, 0xD8};
    size_t segLen = exif.size() + 2;
    d.push_back(0xFF);
    d.push_back(0xE1);
    d.push_back(static_cast<uint8_t>((segLen >> 8) & 0xFF));
    d.push_back(static_cast<uint8_t>(segLen & 0xFF));
    d.insert(d.end(), exif.begin(), exif.end());
    d.push_back(0xFF); d.push_back(0xC0);
    d.push_back(0x00); d.push_back(0x0B);
    d.push_back(0x08);
    d.push_back(0x01); d.push_back(0xE0);
    d.push_back(0x02); d.push_back(0x80);
    d.push_back(0x01);
    d.push_back(0x01); d.push_back(0x11); d.push_back(0x00);
    d.push_back(0xFF); d.push_back(0xD9);
    return d;
}

// A raw MPEG1 Layer III stream: 128 kbps, 44.1 kHz, stereo. With
// xingFrames > 0 an "Info" VBR header carrying that frame count is
// placed after the side info of the first frame.
std::vector<uint8_t> mp3AudioBytes(size_t totalBytes, uint32_t xingFrames) {
    std::vector<uint8_t> d{0xFF, 0xFB, 0x90, 0x00};
    if (xingFrames > 0) {
        d.resize(4 + 32, 0x00);  // side info (stereo: 32 bytes)
        const char* tag = "Info";
        for (int i = 0; i < 4; ++i)
            d.push_back(static_cast<uint8_t>(tag[i]));
        auto be32 = [&](uint32_t v) {
            d.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
            d.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            d.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            d.push_back(static_cast<uint8_t>(v & 0xFF));
        };
        be32(0x1);  // flags: frames field present
        be32(xingFrames);
    }
    if (d.size() < totalBytes) d.resize(totalBytes, 0x00);
    return d;
}

std::vector<uint8_t> id3Bytes(const std::string& title,
                              const std::string& artist,
                              const std::string& album) {
    std::vector<uint8_t> d{'I', 'D', '3', 0x03, 0x00, 0x00,
                           0x00, 0x00, 0x00, 0x00};
    auto frame = [&](const char* id, const std::string& value) {
        for (int i = 0; i < 4; ++i) d.push_back(static_cast<uint8_t>(id[i]));
        uint32_t len = static_cast<uint32_t>(value.size() + 1);
        d.push_back(static_cast<uint8_t>((len >> 24) & 0xFF));
        d.push_back(static_cast<uint8_t>((len >> 16) & 0xFF));
        d.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        d.push_back(static_cast<uint8_t>(len & 0xFF));
        d.push_back(0x00); d.push_back(0x00);  // flags
        d.push_back(0x00);                     // encoding: ISO-8859-1
        for (char c : value) d.push_back(static_cast<uint8_t>(c));
    };
    frame("TIT2", title);
    frame("TPE1", artist);
    frame("TALB", album);
    // syncsafe total size (bytes after the 10-byte header)
    uint32_t total = static_cast<uint32_t>(d.size() - 6);
    uint32_t ss = ((total & 0x7F) << 0) | (((total >> 7) & 0x7F) << 8) |
                  (((total >> 14) & 0x7F) << 16) | (((total >> 21) & 0x7F) << 24);
    d[6] = static_cast<uint8_t>((ss >> 24) & 0xFF);
    d[7] = static_cast<uint8_t>((ss >> 16) & 0xFF);
    d[8] = static_cast<uint8_t>((ss >> 8) & 0xFF);
    d[9] = static_cast<uint8_t>(ss & 0xFF);
    return d;
}

std::vector<uint8_t> pdfBytes(int pages) {
    std::string body = "%PDF-1.4\n";
    for (int i = 0; i < pages; ++i)
        body += "<< /Type /Page /MediaBox [0 0 612 792] >>\n";
    body += "<< /Type /Pages /Count " + std::to_string(pages) + " >>\n";
    return std::vector<uint8_t>(body.begin(), body.end());
}

}  // namespace

TEST(extractor_text_stats) {
    auto ex = extract::makeTextExtractor();
    CHECK(ex->applies("text/plain"));
    CHECK(ex->applies("application/json"));
    CHECK(!ex->applies("image/png"));
    std::string text = "hello world\nhello again";
    Json patch = ex->extract(
        reinterpret_cast<const uint8_t*>(text.data()), text.size(),
        "text/plain");
    CHECK(patch.isObject());
    CHECK_EQ(patch.get("words").asInt(0), int64_t(4));
    CHECK_EQ(patch.get("unique_words").asInt(0), int64_t(3));
    CHECK_EQ(patch.get("chars").asInt(0), int64_t(23));
    CHECK_EQ(patch.get("lines").asInt(0), int64_t(2));
}

TEST(extractor_html_title_and_links) {
    auto ex = extract::makeHtmlExtractor();
    CHECK(ex->applies("text/html"));
    std::string html =
        "<html><head><title>My Page</title>"
        "<style>body{color:red}</style></head>"
        "<body><a href=\"a.html\">one</a> <a href='b.html'>two</a>"
        "<script>var x = 'ignored words';</script></body></html>";
    Json patch = ex->extract(
        reinterpret_cast<const uint8_t*>(html.data()), html.size(),
        "text/html");
    CHECK_EQ(patch.get("title").asString(""), std::string("My Page"));
    CHECK_EQ(patch.get("links").asInt(0), int64_t(2));
    // script/style content must not count as text
    CHECK_EQ(patch.get("text.words").asInt(0), int64_t(4));
}

TEST(extractor_image_dimensions) {
    auto ex = extract::makeImageExtractor();
    CHECK(ex->applies("image/png"));
    CHECK(ex->applies("image/jpeg"));
    CHECK(ex->applies("image/gif"));
    CHECK(ex->applies("image/webp"));

    Json png = ex->extract(pngBytes(640, 480).data(), 26, "image/png");
    CHECK_EQ(png.get("width").asInt(0), int64_t(640));
    CHECK_EQ(png.get("height").asInt(0), int64_t(480));

    std::vector<uint8_t> gif = gifBytes(320, 200);
    Json g = ex->extract(gif.data(), gif.size(), "image/gif");
    CHECK_EQ(g.get("width").asInt(0), int64_t(320));
    CHECK_EQ(g.get("height").asInt(0), int64_t(200));

    std::vector<uint8_t> jpg = jpegBytes(1920, 1080);
    Json j = ex->extract(jpg.data(), jpg.size(), "image/jpeg");
    CHECK_EQ(j.get("width").asInt(0), int64_t(1920));
    CHECK_EQ(j.get("height").asInt(0), int64_t(1080));

    // truncated / invalid content yields an empty patch, no throw
    std::vector<uint8_t> junk{0x00, 0x01, 0x02};
    Json bad = ex->extract(junk.data(), junk.size(), "image/png");
    CHECK(bad.isObject());
    CHECK_EQ(bad.size(), size_t(0));
}

TEST(extractor_mp3_id3_tags) {
    auto ex = extract::makeAudioExtractor();
    CHECK(ex->applies("audio/mpeg"));
    CHECK(!ex->applies("audio/ogg"));
    std::vector<uint8_t> mp3 = id3Bytes("Song Title", "The Artist", "Album X");
    Json patch = ex->extract(mp3.data(), mp3.size(), "audio/mpeg");
    CHECK_EQ(patch.get("title").asString(""), std::string("Song Title"));
    CHECK_EQ(patch.get("artist").asString(""), std::string("The Artist"));
    CHECK_EQ(patch.get("album").asString(""), std::string("Album X"));

    // no ID3 tag: the audio frames still yield a duration
    std::vector<uint8_t> raw = mp3AudioBytes(0, 0);  // 2s of MPEG1 Layer III
    Json none = ex->extract(raw.data(), raw.size(), "audio/mpeg");
    CHECK_EQ(none.size(), size_t(1));
    CHECK(none.get("duration").isNumber());
}

TEST(extractor_mp3_duration) {
    auto ex = extract::makeAudioExtractor();

    // CBR estimate: MPEG1 Layer III at 128 kbps, 2 seconds of audio
    std::vector<uint8_t> cbr = mp3AudioBytes(32000, 0);
    Json patch = ex->extract(cbr.data(), cbr.size(), "audio/mpeg");
    CHECK_EQ(patch.get("duration").asNumber(-1), 2.0);

    // VBR: a Xing header carries the exact frame count
    std::vector<uint8_t> vbr = mp3AudioBytes(417, 100);  // frames field
    patch = ex->extract(vbr.data(), vbr.size(), "audio/mpeg");
    // 100 frames * 1152 samples / 44100 Hz
    CHECK(patch.get("duration").asNumber(-1) > 2.61);
    CHECK(patch.get("duration").asNumber(-1) < 2.62);

    // empty and junk content: no duration, no throw
    std::vector<uint8_t> junk{0x00, 0x01, 0x02, 0x03};
    Json bad = ex->extract(junk.data(), junk.size(), "audio/mpeg");
    CHECK_EQ(bad.size(), size_t(0));

    // duration is searchable: audio.duration ends up in the metadata and
    // range queries match it (60s at 128 kbps = 960000 bytes)
    Fixture f;
    Json meta = f.put("long.mp3", mp3AudioBytes(960000, 0), "audio/mpeg");
    (void)meta;
    Json q = Json::makeObject();
    Json cond = Json::makeObject();
    cond.set("$gte", 59.0);
    cond.set("$lte", 61.0);
    q.set("audio.duration", cond);
    Json hits = f.access->itemFind(adminCtx(), "v", q, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), std::string("long.mp3"));
}

TEST(extractor_pdf_page_count) {
    auto ex = extract::makePdfExtractor();
    CHECK(ex->applies("application/pdf"));
    CHECK(!ex->applies("application/epub+zip"));
    std::vector<uint8_t> pdf = pdfBytes(3);
    Json patch = ex->extract(pdf.data(), pdf.size(), "application/pdf");
    CHECK_EQ(patch.get("pages").asInt(0), int64_t(3));

    // /Count fallback when no inline /Page objects
    std::string only =
        "%PDF-1.4\n<< /Type /Pages /Count 7 /Kids [] >>\n%%EOF";
    Json f = ex->extract(reinterpret_cast<const uint8_t*>(only.data()),
                         only.size(), "application/pdf");
    CHECK_EQ(f.get("pages").asInt(0), int64_t(7));

    // not a PDF: empty patch
    std::string junk = "hello world";
    Json bad = ex->extract(reinterpret_cast<const uint8_t*>(junk.data()),
                           junk.size(), "application/pdf");
    CHECK_EQ(bad.size(), size_t(0));
}

TEST(extraction_service_namespace_merge) {
    Fixture f;
    Json meta = f.put("note.txt",
                      std::vector<uint8_t>{'h', 'i', ' ', 'y', 'o', 'u'},
                      "text/plain");
    // text extractor wrote under its namespace and set extracted=true
    CHECK_EQ(meta.get("extracted").asBool(false), true);
    CHECK_EQ(meta.getPath("text.words").asInt(0), int64_t(2));

    // manually set metadata survives re-extraction (not in text.* ns)
    Json cur = f.access->itemMeta(adminCtx(), "v", meta.get("uid").asString());
    Json patch = Json::makeObject();
    patch.set("mynote", "keep me");
    (void)f.access->itemMetaSet(adminCtx(), "v", meta.get("uid").asString(),
                                patch, {});

    Json report = f.access->itemExtract(adminCtx(), "v", false,
                                        {meta.get("uid").asString()});
    CHECK_EQ(report.get("extracted").asInt(-1), int64_t(0));
    Json after = f.access->itemMeta(adminCtx(), "v", meta.get("uid").asString());
    CHECK_EQ(after.get("mynote").asString(""), std::string("keep me"));
    CHECK_EQ(after.getPath("text.words").asInt(0), int64_t(2));
}

TEST(extraction_on_write_trigger_and_manual) {
    Fixture f;
    // on-write: image dims merged into the fresh metadata
    std::vector<uint8_t> img = pngBytes(800, 600);
    Json meta = f.put("photo.png", img, "image/png");
    CHECK_EQ(meta.getPath("image.width").asInt(0), int64_t(800));
    CHECK_EQ(meta.getPath("image.height").asInt(0), int64_t(600));
    CHECK_EQ(meta.get("extracted").asBool(false), true);

    // no extractor applies -> no extracted flag
    Json other = f.put("blob.bin", std::vector<uint8_t>{1, 2, 3},
                       "application/octet-stream");
    CHECK(!other.contains("extracted"));
    // webp dims parsed from the VP8L header
    std::vector<uint8_t> webp = {
        0x52, 0x49, 0x46, 0x46, 0x90, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
        0x56, 0x50, 0x38, 0x4C, 0x84, 0x00, 0x00, 0x00, 0x2F, 0x27, 0x40, 0x07,
        0x10, 0xB9, 0x0A, 0x44, 0xF4, 0x3F, 0x76, 0x51, 0x88, 0xE8, 0x7F, 0xC0,
        0x68, 0xDB, 0x36, 0x93, 0x69, 0xFF, 0xEC, 0xFF, 0x37, 0x0C, 0x0E, 0x0E,
        0x29, 0x68, 0xDB, 0x46, 0xDA, 0x77, 0x67, 0xFE, 0xE4, 0x8A, 0xC7, 0x81,
        0x24, 0x49, 0xA6, 0x35, 0xCF, 0xB6, 0x6D, 0xBF, 0xF7, 0x6D, 0x5B, 0xF7,
        0x3F, 0xCF, 0x0F, 0x01, 0x49, 0xE2, 0xF3, 0xE8, 0xF9, 0x0F, 0x1A, 0xA6,
        0x60, 0xFE, 0x01, 0x40, 0x07, 0x0F, 0x12, 0xF4, 0xB0, 0xC1, 0x43, 0x1C,
        0x39, 0x54, 0xE8, 0x63, 0x86, 0x0D, 0x77, 0xFC, 0x08, 0x11, 0x4F, 0x1A,
        0x39, 0xCA, 0xA9, 0xA3, 0x45, 0x3F, 0xA3, 0x98, 0x60, 0x36, 0x8B, 0x58,
        0x61, 0x33, 0xBB, 0x38, 0xE0, 0x34, 0x97, 0xB8, 0xE1, 0x31, 0xAF, 0xF8,
        0xE0, 0x77, 0x16, 0xCA, 0x82, 0x2C, 0xFC, 0x2C, 0x6A, 0xA8, 0x1B, 0xAA,
        0x86, 0x72, 0xA4, 0xCD, 0x7E, 0x45, 0x59, 0x00};
    Json wmeta = f.put("pic.webp", webp, "image/webp");
    CHECK_EQ(wmeta.getPath("image.width").asInt(0), int64_t(40));
    CHECK_EQ(wmeta.getPath("image.height").asInt(0), int64_t(30));

    // manual: --all report
    Json report = f.access->itemExtract(adminCtx(), "v", true, {});
    CHECK(report.isObject());
    CHECK(report.get("extracted").isNumber());
    CHECK(report.get("keys_updated").isNumber());

    // manual: by uid, unknown uid reported as error
    Json bad = f.access->itemExtract(adminCtx(), "v", false, {"nonexistent"});
    CHECK(bad.contains("errors"));
    CHECK_EQ(bad.get("errors").size(), size_t(1));
}

TEST(image_exif_orientation_and_datetime) {
    Fixture f;
    std::vector<uint8_t> img =
        exifJpegBytes(640, 480, 6, "2019:07:20 14:30:00");
    Json meta = f.put("photo.jpg", img, "image/jpeg");
    CHECK_EQ(meta.getPath("image.width").asInt(0), int64_t(640));
    CHECK_EQ(meta.getPath("image.height").asInt(0), int64_t(480));
    CHECK_EQ(meta.getPath("image.orientation").asInt(0), int64_t(6));
    // 2019-07-20 14:30:00 UTC
    CHECK_EQ(meta.getPath("image.mtime").asInt(0), int64_t(1563633000));
}

TEST(image_exif_big_endian) {
    Fixture f;
    std::vector<uint8_t> img =
        exifJpegBytes(100, 50, 1, "2020:01:02 03:04:05", false);
    Json meta = f.put("photo.jpg", img, "image/jpeg");
    CHECK_EQ(meta.getPath("image.orientation").asInt(0), int64_t(1));
    CHECK_EQ(meta.getPath("image.mtime").asInt(0), int64_t(1577934245));
}

TEST(image_exif_absent_still_dims) {
    Fixture f;
    std::vector<uint8_t> img = jpegBytes(320, 240);
    Json meta = f.put("plain.jpg", img, "image/jpeg");
    CHECK_EQ(meta.getPath("image.width").asInt(0), int64_t(320));
    CHECK(!meta.getPath("image.orientation").isNumber());
    CHECK(!meta.getPath("image.mtime").isNumber());
}

TEST(image_exif_make_model_gps_and_location) {
    Fixture f;
    f.extraction->setGeoLookup(geo::makeGeonamesLookup(""));
    std::vector<uint8_t> img = fullExifJpegBytes();
    Json meta = f.put("photo.jpg", img, "image/jpeg");
    CHECK_EQ(meta.getPath("image.make").asString(""),
             std::string("TestCam"));
    CHECK_EQ(meta.getPath("image.model").asString(""),
             std::string("Model X"));
    CHECK_EQ(meta.getPath("image.software").asString(""), std::string("v1.0"));
    CHECK_EQ(meta.getPath("image.iso").asInt(0), int64_t(200));
    CHECK(meta.getPath("image.exposure_time").asNumber(0) > 0.00399);
    CHECK(meta.getPath("image.exposure_time").asNumber(0) < 0.00401);
    CHECK_EQ(meta.getPath("image.f_number").asNumber(0), 2.8);
    CHECK_EQ(meta.getPath("image.focal_length").asNumber(0), 50.0);
    CHECK_EQ(meta.getPath("image.mtime").asInt(0), int64_t(1619863200));

    double lat = meta.getPath("image.gps.latitude").asNumber(-1);
    CHECK(lat > 48.2081);
    CHECK(lat < 48.2082);
    double lon = meta.getPath("image.gps.longitude").asNumber(-1);
    CHECK(lon > 16.3733);
    CHECK(lon < 16.3734);
    CHECK_EQ(meta.getPath("image.gps.altitude").asNumber(0), 156.0);

    // the GPS coordinates lift into location (spec semantics
    // "Location/GPS"), so photos are findable by place
    CHECK_EQ(meta.getPath("location.lat").asNumber(-1000), lat);
    CHECK_EQ(meta.getPath("location.long").asNumber(-1000), lon);
    CHECK_EQ(meta.getPath("location.elevation").asNumber(0), 156.0);
    // reverse geocoding: the Vienna coordinates resolve to the city
    CHECK_EQ(meta.getPath("location.city").asString(""), std::string("Vienna"));
    CHECK_EQ(meta.getPath("location.country").asString(""), std::string("AT"));
}

TEST(image_png_text_chunks) {
    Fixture f;
    std::vector<uint8_t> img = pngTextBytes(320, 240);
    Json meta = f.put("art.png", img, "image/png");
    CHECK_EQ(meta.getPath("image.width").asInt(0), int64_t(320));
    CHECK_EQ(meta.getPath("image.title").asString(""), std::string("Summer party"));
    CHECK_EQ(meta.getPath("image.artist").asString(""), std::string("Jane Doe"));
    CHECK_EQ(meta.getPath("image.description").asString(""),
             std::string("Photos from the trip"));
    // the Comment keyword has no mapping
    CHECK(!meta.getPath("image.comment").isString());
}

TEST(image_jpeg_xmp) {
    Fixture f;
    std::vector<uint8_t> img = xmpJpegBytes();
    Json meta = f.put("trip.jpg", img, "image/jpeg");
    CHECK_EQ(meta.getPath("image.title").asString(""), std::string("Trip 2026"));
    CHECK_EQ(meta.getPath("image.description").asString(""),
             std::string("Road & train"));  // XML entities unescaped
    CHECK_EQ(meta.getPath("image.artist").asString(""), std::string("Jane Doe"));
}

TEST(video_mp4_duration_and_dims) {
    Fixture f;
    auto ex = extract::makeVideoExtractor();
    CHECK(ex->applies("video/mp4"));
    CHECK(ex->applies("video/quicktime"));
    std::vector<uint8_t> mp4 = mp4Bytes();
    Json patch = ex->extract(mp4.data(), mp4.size(), "video/mp4");
    CHECK_EQ(patch.get("duration").asNumber(0), 10.0);
    CHECK_EQ(patch.get("width").asNumber(0), 1280.0);
    CHECK_EQ(patch.get("height").asNumber(0), 720.0);
    // creation 4000000000 (QuickTime epoch) -> 1917155200 epoch seconds
    CHECK_EQ(patch.get("mtime").asNumber(0), 1917155200.0);

    // junk content: empty patch, no throw
    std::vector<uint8_t> junk{0x00, 0x01, 0x02, 0x03};
    CHECK_EQ(ex->extract(junk.data(), junk.size(), "video/mp4").size(), size_t(0));

    // and through the full write path
    Json meta = f.put("clip.mp4", mp4, "video/mp4");
    CHECK_EQ(meta.getPath("video.duration").asNumber(0), 10.0);
    CHECK_EQ(meta.getPath("video.width").asNumber(0), 1280.0);
}

TEST(video_webm_duration_and_dims) {
    Fixture f;
    auto ex = extract::makeVideoExtractor();
    CHECK(ex->applies("video/webm"));
    CHECK(ex->applies("video/x-matroska"));
    std::vector<uint8_t> webm = webmBytes();
    Json patch = ex->extract(webm.data(), webm.size(), "video/webm");
    CHECK_EQ(patch.get("duration").asNumber(0), 10.0);
    CHECK_EQ(patch.get("width").asNumber(0), 1280.0);
    CHECK_EQ(patch.get("height").asNumber(0), 720.0);
    CHECK_EQ(patch.get("mtime").asNumber(0), 1700000000.0);

    // truncated EBML: empty patch, no throw
    std::vector<uint8_t> junk{0x1A, 0x45, 0xDF, 0xA3, 0x01, 0x02};
    CHECK_EQ(ex->extract(junk.data(), junk.size(), "video/webm").size(),
             size_t(0));
    // not EBML at all
    std::vector<uint8_t> junk2{0x00, 0x01, 0x02, 0x03, 0x04, 0x05};
    CHECK_EQ(ex->extract(junk2.data(), junk2.size(), "video/webm").size(),
             size_t(0));

    // and through the full write path
    Json meta = f.put("clip.webm", webm, "video/webm");
    CHECK_EQ(meta.getPath("video.duration").asNumber(0), 10.0);
    CHECK_EQ(meta.getPath("video.width").asNumber(0), 1280.0);
}

#ifdef METAFS_HAVE_ZLIB
TEST(image_png_ztxt_itxt_chunks) {
    Fixture f;
    std::vector<uint8_t> img = pngCompressedTextBytes(320, 240);
    Json meta = f.put("art.png", img, "image/png");
    CHECK_EQ(meta.getPath("image.width").asInt(0), int64_t(320));
    CHECK_EQ(meta.getPath("image.title").asString(""),
             std::string("Pool Party"));
    CHECK_EQ(meta.getPath("image.artist").asString(""), std::string("Jane Doe"));
    CHECK_EQ(meta.getPath("image.description").asString(""),
             std::string("compressed & fine"));
}

TEST(doc_ooxml_core_metadata) {
    Fixture f;
    auto ex = extract::makeDocExtractor();
    const char* kDocx =
        "application/vnd.openxmlformats-officedocument"
        ".wordprocessingml.document";
    CHECK(ex->applies(kDocx));
    std::vector<uint8_t> docx = docxBytes();
    Json patch = ex->extract(docx.data(), docx.size(), kDocx);
    CHECK_EQ(patch.get("title").asString(""), std::string("Thesis Draft"));
    CHECK_EQ(patch.get("author").asString(""), std::string("Jane Doe"));
    CHECK_EQ(patch.get("editor").asString(""), std::string("John Editor"));
    CHECK_EQ(patch.get("subject").asString(""),
             std::string("Renovation & planning"));
    CHECK_EQ(patch.get("keywords").asString(""),
             std::string("thesis; metafs"));
    CHECK_EQ(patch.get("created").asNumber(0), 1714557600.0);
    CHECK_EQ(patch.get("mtime").asNumber(0), 1718454600.0);

    // and through the full write path (doc.* namespace)
    Json meta = f.put("thesis.docx", docx, kDocx);
    CHECK_EQ(meta.getPath("doc.title").asString(""),
             std::string("Thesis Draft"));
    CHECK_EQ(meta.getPath("doc.author").asString(""), std::string("Jane Doe"));
    CHECK_EQ(meta.getPath("doc.mtime").asNumber(0), 1718454600.0);

    // junk zip-less content: empty patch, no throw
    std::vector<uint8_t> junk{'P', 'K', 3, 4};
    CHECK_EQ(ex->extract(junk.data(), junk.size(), kDocx).size(), size_t(0));
}

TEST(doc_odf_metadata) {
    Fixture f;
    const char* kOdt = "application/vnd.oasis.opendocument.text";
    std::vector<uint8_t> odt = odtBytes();
    Json meta = f.put("plan.odt", odt, kOdt);
    CHECK_EQ(meta.getPath("doc.title").asString(""), std::string("Party Plan"));
    CHECK_EQ(meta.getPath("doc.author").asString(""), std::string("Jane Doe"));
    CHECK_EQ(meta.getPath("doc.description").asString(""),
             std::string("Guests & supplies"));
    CHECK_EQ(meta.getPath("doc.creator_tool").asString(""),
             std::string("MetaWriter/1.0"));
    CHECK_EQ(meta.getPath("doc.keywords").asString(""),
             std::string("party, summer"));
    CHECK_EQ(meta.getPath("doc.created").asNumber(0), 1714557600.0);
    CHECK_EQ(meta.getPath("doc.mtime").asNumber(0), 1718454600.0);
}

TEST(doc_epub_metadata) {
    Fixture f;
    std::vector<uint8_t> epub = epubBytes();
    Json meta = f.put("book.epub", epub, "application/epub+zip");
    CHECK_EQ(meta.getPath("doc.title").asString(""), std::string("Summer Tales"));
    CHECK_EQ(meta.getPath("doc.author").asString(""),
             std::string("Janne Kirjoittaja"));
    CHECK_EQ(meta.getPath("doc.publisher").asString(""),
             std::string("North Press"));
    CHECK_EQ(meta.getPath("doc.language").asString(""), std::string("en"));
    CHECK_EQ(meta.getPath("doc.description").asString(""),
             std::string("Stories & songs"));
    CHECK_EQ(meta.getPath("doc.mtime").asNumber(0), 1718454600.0);
}

TEST(doc_whole_format_families) {
    Fixture f;
    auto ex = extract::makeDocExtractor();
    // every OOXML member carries docProps/core.xml, every ODF member
    // meta.xml: the whole families apply (macro-enabled files,
    // templates, drawings, formulas, Base databases)
    CHECK(ex->applies("application/vnd.openxmlformats-officedocument"
                      ".wordprocessingml.document.macroEnabled.12"));
    CHECK(ex->applies("application/vnd.openxmlformats-officedocument"
                      ".wordprocessingml.template"));
    CHECK(ex->applies("application/vnd.openxmlformats-officedocument"
                      ".spreadsheetml.sheet.macroEnabled.12"));
    CHECK(ex->applies("application/vnd.openxmlformats-officedocument"
                      ".presentationml.template"));
    CHECK(ex->applies("application/vnd.oasis.opendocument.text-template"));
    CHECK(ex->applies("application/vnd.oasis.opendocument.graphics"));
    CHECK(ex->applies("application/vnd.oasis.opendocument.formula"));
    CHECK(ex->applies("application/vnd.oasis.opendocument.database"));
    // unrelated zips stay out
    CHECK(!ex->applies("application/zip"));

    // an .xlsm carries the same docProps/core.xml as the .docx builder
    const char* kXlsm =
        "application/vnd.openxmlformats-officedocument"
        ".spreadsheetml.sheet.macroEnabled.12";
    Json meta = f.put("sheet.xlsm", docxBytes(), kXlsm);
    CHECK_EQ(meta.getPath("doc.title").asString(""),
             std::string("Thesis Draft"));
    CHECK_EQ(meta.getPath("doc.author").asString(""), std::string("Jane Doe"));

    // an ODF template carries the same meta.xml as the .odt builder,
    // and the extension alone routes it there (guessMime -> extractor)
    Json meta2 = f.put("draw.otg", odtBytes(), "");
    CHECK_EQ(meta2.getPath("doc.title").asString(""),
             std::string("Party Plan"));
    CHECK_EQ(meta2.getPath("doc.creator_tool").asString(""),
             std::string("MetaWriter/1.0"));
    CHECK_EQ(meta2.getPath("doc.keywords").asString(""),
             std::string("party, summer"));
}
#endif  // METAFS_HAVE_ZLIB

TEST(extractor_command_plugin) {
    // a shell "handler" reading stdin, emitting a JSON patch
    std::string dir = mkTempDir();
    std::string script = dir + "/count.sh";
    FILE* s = fopen(script.c_str(), "wb");
    std::fputs("#!/bin/sh\n"
               "cat > /dev/null\n"
               "echo '{\"bytes_read\": 123, \"tool\": \"count\"}'\n",
               s);
    std::fclose(s);
    chmod(script.c_str(), 0755);

    extract::CommandExtractor ex("count", {"image/*"}, "sh " + script);
    CHECK_EQ(ex.name(), std::string("count"));
    CHECK(ex.applies("image/png"));
    CHECK(ex.applies("image/jpeg"));
    CHECK(!ex.applies("text/plain"));
    std::vector<uint8_t> data{0x89, 0x50, 0x4E, 0x47};
    Json patch = ex.extract(data.data(), data.size(), "image/png");
    CHECK_EQ(patch.get("bytes_read").asInt(0), int64_t(123));
    CHECK_EQ(patch.get("tool").asString(""), std::string("count"));
}

TEST(extractor_command_plugin_config_load) {
    std::string dir = mkTempDir();
    std::string cfg = dir + "/extractors.json";
    FILE* s = fopen(cfg.c_str(), "wb");
    std::fputs("[{\"name\":\"exiftool\",\"mime\":[\"image/*\"],"
               "\"command\":\"exiftool -j -\"},"
               "{\"name\":\"broken\",\"mime\":\"image/*\",\"command\":\"x\"},"
               "{\"name\":\"nomime\",\"command\":\"x\"}]",
               s);
    std::fclose(s);
    auto list = extract::loadCommandExtractors(cfg);
    CHECK_EQ(list.size(), size_t(1));
    CHECK_EQ(list[0]->name(), std::string("exiftool"));
    CHECK(list[0]->applies("image/tiff"));

    // missing config -> no plugins
    auto none = extract::loadCommandExtractors(dir + "/missing.json");
    CHECK_EQ(none.size(), size_t(0));
}

TEST(extraction_plugin_end_to_end) {
    // LocalAccessApi wires built-ins + config plugins; on-write runs them
    std::string dir = mkTempDir();
    std::string script = dir + "/shout.sh";
    FILE* s = fopen(script.c_str(), "wb");
    std::fputs("#!/bin/sh\n"
               "cat > /dev/null\n"
               "echo '{\"shouted\": true}'\n",
               s);
    std::fclose(s);
    chmod(script.c_str(), 0755);

    std::string root = dir + "/root";
    LocalAccessApi::Options opts;
    opts.root = root;
    opts.dbPath = root + "/api.db";
    LocalAccessApi api(opts);

    FILE* c = fopen((root + "/extractors.json").c_str(), "wb");
    std::fputs(("[{\"name\":\"shout\",\"mime\":[\"text/plain\"],"
                "\"command\":\"sh " +
                script + "\"}]")
                   .c_str(),
               c);
    std::fclose(c);

    // re-instantiate so the config is picked up
    LocalAccessApi api2(opts);
    api2.volumeCreate("v");
    Json meta = api2.itemPutData("v", "hello.txt", "0", "hello world", 11);
    CHECK_EQ(meta.getPath("shout.shouted").asBool(false), true);
    CHECK_EQ(meta.getPath("text.words").asInt(0), int64_t(2));
    Json report = api2.itemExtract("v", true, {});
    CHECK(report.isObject());
}

// ---- audio formats (US-24): WAV, FLAC, Ogg Vorbis, M4A -------------

std::shared_ptr<extract::Extractor> audioExtractorFor(const std::string& mime) {
    for (auto& ex : extract::makeAudioFormatExtractors())
        if (ex->applies(mime)) return ex;
    return nullptr;
}

std::vector<uint8_t> wavBytes(uint32_t sampleRate, uint16_t channels,
                              uint16_t bits, uint64_t dataBytes) {
    uint32_t byteRate = sampleRate * channels * bits / 8;
    std::vector<uint8_t> d{'R', 'I', 'F', 'F', 0, 0, 0, 0,
                           'W', 'A', 'V', 'E'};
    auto le32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) d.push_back(static_cast<uint8_t>(v >> (i * 8)));
    };
    auto le16 = [&](int v) {
        d.push_back(static_cast<uint8_t>(v & 0xFF));
        d.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    };
    d.insert(d.end(), {'f', 'm', 't', ' '});
    le32(16);
    le16(1);           // PCM
    le16(channels);
    le32(sampleRate);
    le32(byteRate);
    le16(channels * bits / 8);
    le16(bits);
    d.insert(d.end(), {'d', 'a', 't', 'a'});
    le32(static_cast<uint32_t>(dataBytes));
    d.resize(d.size() + dataBytes, 0);
    return d;
}

std::vector<uint8_t> flacBytes(uint32_t sampleRate, uint16_t channels,
                               uint16_t bits, uint64_t totalSamples,
                               const std::vector<std::string>& comments) {
    std::vector<uint8_t> d{'f', 'L', 'a', 'C'};
    // STREAMINFO (type 0, last = false): 34-byte body
    std::vector<uint8_t> info(34, 0);
    uint64_t packed = (static_cast<uint64_t>(sampleRate) << 44) |
                     (static_cast<uint64_t>(channels - 1) << 41) |
                     (static_cast<uint64_t>(bits - 1) << 36) |
                     (totalSamples & 0xFFFFFFFFFULL);
    for (size_t i = 0; i < 8; ++i)
        info[10 + i] = static_cast<uint8_t>(packed >> ((7 - i) * 8));
    d.push_back(0x00);
    d.push_back(0); d.push_back(0); d.push_back(34);
    d.insert(d.end(), info.begin(), info.end());
    // VORBIS_COMMENT (type 4)
    std::vector<uint8_t> body;
    auto le32b = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) body.push_back(static_cast<uint8_t>(v >> (i * 8)));
    };
    le32b(0);  // empty vendor
    le32b(static_cast<uint32_t>(comments.size()));
    for (const auto& c : comments) {
        le32b(static_cast<uint32_t>(c.size()));
        body.insert(body.end(), c.begin(), c.end());
    }
    d.push_back(0x80 | 4);  // type 4, last block
    d.push_back(static_cast<uint8_t>(body.size() >> 16));
    d.push_back(static_cast<uint8_t>(body.size() >> 8));
    d.push_back(static_cast<uint8_t>(body.size()));
    d.insert(d.end(), body.begin(), body.end());
    return d;
}

std::vector<uint8_t> oggPage(uint8_t headerType, uint64_t granule,
                             const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> d{'O', 'g', 'g', 'S', 0, headerType};
    for (int i = 0; i < 8; ++i)
        d.push_back(static_cast<uint8_t>(granule >> (i * 8)));
    d.insert(d.end(), {1, 0, 0, 0});   // serial
    d.insert(d.end(), {0, 0, 0, 0});   // sequence (ignored by us)
    d.insert(d.end(), {0, 0, 0, 0});   // crc (unchecked by us)
    // one lacing value when the packet fits, else 255-run + rest
    size_t n = payload.size();
    size_t full = n / 255;
    d.push_back(static_cast<uint8_t>(
        full + (n % 255 == 0 ? 0 : 1)));
    if (n % 255 == 0 && full > 0) d[26] = static_cast<uint8_t>(full);
    for (size_t i = 0; i < full && n > 0; ++i) d.push_back(255);
    if (n % 255 != 0) d.push_back(static_cast<uint8_t>(n % 255));
    d.insert(d.end(), payload.begin(), payload.end());
    return d;
}

std::vector<uint8_t> oggVorbisBytes(uint32_t sampleRate,
                                    const std::vector<std::string>& comments,
                                    uint64_t totalSamples) {
    // page 0: identification header
    std::vector<uint8_t> ident{0x01, 'v', 'o', 'r', 'b', 'i', 's'};
    for (int i = 0; i < 4; ++i) ident.push_back(0);  // version
    ident.push_back(2);                               // channels
    for (int i = 0; i < 4; ++i)
        ident.push_back(static_cast<uint8_t>(sampleRate >> (i * 8)));
    for (int i = 0; i < 12; ++i) ident.push_back(0);  // bitrates
    std::vector<uint8_t> out = oggPage(0x02, 0, ident);
    // page 1: comment header
    std::vector<uint8_t> com{0x03, 'v', 'o', 'r', 'b', 'i', 's'};
    auto le32c = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) com.push_back(static_cast<uint8_t>(v >> (i * 8)));
    };
    le32c(0);
    le32c(static_cast<uint32_t>(comments.size()));
    for (const auto& c : comments) {
        le32c(static_cast<uint32_t>(c.size()));
        com.insert(com.end(), c.begin(), c.end());
    }
    std::vector<uint8_t> page2 = oggPage(0x00, 0, com);
    out.insert(out.end(), page2.begin(), page2.end());
    // page 2: end of stream with the total sample count
    std::vector<uint8_t> page3 = oggPage(0x04, totalSamples, {});
    out.insert(out.end(), page3.begin(), page3.end());
    return out;
}

std::vector<uint8_t> m4aBytes(uint32_t timescale, uint64_t duration) {
    auto be32 = [](uint32_t v) {
        return std::vector<uint8_t>{static_cast<uint8_t>(v >> 24),
                                    static_cast<uint8_t>(v >> 16),
                                    static_cast<uint8_t>(v >> 8),
                                    static_cast<uint8_t>(v)};
    };
    auto atom = [&](const char* type, const std::vector<uint8_t>& body) {
        std::vector<uint8_t> a = be32(static_cast<uint32_t>(8 + body.size()));
        for (int i = 0; i < 4; ++i) a.push_back(static_cast<uint8_t>(type[i]));
        a.insert(a.end(), body.begin(), body.end());
        return a;
    };
    // mvhd v0: version+flags(4) creation(4) mod(4) timescale(4) dur(4)
    std::vector<uint8_t> mvhd(4, 0);
    for (uint32_t v : {0u, 0u, timescale,
                       static_cast<uint32_t>(duration & 0xFFFFFFFFULL)}) {
        std::vector<uint8_t> b = be32(v);
        mvhd.insert(mvhd.end(), b.begin(), b.end());
    }
    std::vector<uint8_t> moov = atom("mvhd", mvhd);
    std::vector<uint8_t> ftyp = atom("ftyp", {'M', '4', 'A', ' ', 0, 0, 0, 0});
    ftyp.insert(ftyp.end(), moov.begin(), moov.end());
    return ftyp;
}

TEST(extractor_wav_duration) {
    auto ex = audioExtractorFor("audio/x-wav");
    CHECK(ex != nullptr);
    CHECK(ex->applies("audio/x-wav"));
    CHECK(!ex->applies("audio/mpeg"));
    // 16000 bytes/s byte rate (8000 Hz, 16-bit mono), 1s of data
    std::vector<uint8_t> wav = wavBytes(8000, 1, 16, 16000);
    Json patch = ex->extract(wav.data(), wav.size(), "audio/x-wav");
    CHECK(patch.get("duration").isNumber());
    CHECK_EQ(patch.get("duration").asInt(0), 1);
    // junk is not a wav
    std::vector<uint8_t> junk{0x00, 0x01, 0x02};
    Json bad = ex->extract(junk.data(), junk.size(), "audio/x-wav");
    CHECK_EQ(bad.size(), size_t(0));
}

TEST(extractor_flac_duration_and_tags) {
    auto ex = audioExtractorFor("audio/flac");
    CHECK(ex != nullptr);
    // 44100 Hz stereo 16-bit, 88200 samples = 2s
    std::vector<uint8_t> flac =
        flacBytes(44100, 2, 16, 88200,
                  {"TITLE=Summer Hit", "ARTIST=The Bands", "GENRE=Pop"});
    Json patch = ex->extract(flac.data(), flac.size(), "audio/flac");
    CHECK_EQ(patch.get("duration").asInt(0), 2);
    CHECK_EQ(patch.get("title").asString(), std::string("Summer Hit"));
    CHECK_EQ(patch.get("artist").asString(), std::string("The Bands"));
    CHECK_EQ(patch.get("genre").asString(), std::string("Pop"));
}

TEST(extractor_ogg_vorbis_duration_and_tags) {
    auto ex = audioExtractorFor("application/ogg");
    CHECK(ex != nullptr);
    // 44100 Hz, 44100 samples = 1s, with tags
    std::vector<uint8_t> ogg = oggVorbisBytes(
        44100, {"TITLE=Ogg Song", "ARTIST=Bard"}, 44100);
    Json patch = ex->extract(ogg.data(), ogg.size(), "application/ogg");
    CHECK_EQ(patch.get("duration").asInt(0), 1);
    CHECK_EQ(patch.get("title").asString(), std::string("Ogg Song"));
    CHECK_EQ(patch.get("artist").asString(), std::string("Bard"));
}

TEST(extractor_m4a_duration) {
    auto ex = audioExtractorFor("audio/mp4");
    CHECK(ex != nullptr);
    CHECK(ex->applies("video/mp4"));
    // timescale 1000, duration 5000 = 5s
    std::vector<uint8_t> m4a = m4aBytes(1000, 5000);
    Json patch = ex->extract(m4a.data(), m4a.size(), "audio/mp4");
    CHECK_EQ(patch.get("duration").asInt(0), 5);
    // junk is not an mp4
    std::vector<uint8_t> junk(64, 0);
    Json bad = ex->extract(junk.data(), junk.size(), "audio/mp4");
    CHECK_EQ(bad.size(), size_t(0));
}

TEST(extractor_audio_durations_searchable) {
    Fixture f;
    // WAV and FLAC durations land in audio.* and match smart ranges
    std::vector<uint8_t> wav = wavBytes(8000, 1, 16, 16000);  // 1s
    f.put("tick.wav", wav, "audio/x-wav");
    std::vector<uint8_t> flac = flacBytes(44100, 2, 16, 88200, {});  // 2s
    f.put("song.flac", flac, "audio/flac");
    Json q = Json::makeObject();
    Json cond = Json::makeObject();
    cond.set("$gte", 0.5);
    cond.set("$lte", 1.5);
    q.set("audio.duration", cond);
    Json hits = f.access->itemFind(adminCtx(), "v", q, "", false, 0, -1);
    bool sawWav = false;
    bool sawFlac = false;
    for (const auto& h : hits.array()) {
        if (h.get("name").asString() == "tick.wav") sawWav = true;
        if (h.get("name").asString() == "song.flac") sawFlac = true;
    }
    CHECK(sawWav);
    CHECK(!sawFlac);  // 2s is outside [0.5, 1.5]
}

int main() { return metatest::runAll("metadata extraction"); }
