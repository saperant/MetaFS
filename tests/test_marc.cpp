#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/compress/ZlibCompressor.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/ArchiveService.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/','t','m','p','/','m','e','t','a','f','s','-','m',
                          'a','r','c','X','X','X','X','X','X','\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    AuthContext ctx;
    Fixture()
        : root(mkTempDir()),
          sqlite(std::make_shared<db::SqliteDatabase>(root + "/t.db")),
          storage(std::make_shared<storage::LocalStorage>(root + "/store")) {
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        auto archive = std::make_shared<ArchiveService>(sqlite, storage);
        if (auto zc = compress::makeZlibCompressor())
            archive->setCompressor(zc);
        access->setArchiveService(archive);
        ctx.username = "admin";
        ctx.isAdmin = true;
        access->volumeCreate(ctx, "v");
    }
    std::string put(const std::string& name, const std::string& parent,
                    const std::string& data) {
        Json meta = access->itemPut(ctx, "v", parent, name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()),
                                    "text/plain");
        return meta.get("uid").asString();
    }
    std::string mkdir(const std::string& name, const std::string& parent) {
        Json meta = access->itemPutFolder(ctx, "v", parent, name);
        return meta.get("uid").asString();
    }
};

}  // namespace

TEST(marc_create_toc_extract_roundtrip) {
    Fixture f;
    // tree: docs/ (folder), docs/readme.md, docs/sub/ (folder),
    //       docs/sub/notes.txt
    std::string docs = f.mkdir("docs", "0");
    std::string readme = f.put("readme.md", docs, "# hello");
    std::string sub = f.mkdir("sub", docs);
    std::string notes = f.put("notes.txt", sub, "note body");
    // metadata on one item survives the roundtrip
    Json patch = Json::makeObject();
    patch.set("title", "My Readme");
    f.access->itemMetaSet(f.ctx, "v", readme, patch, {});

    std::string arc = f.root + "/docs.marc";
    Json rep = f.access->archiveCreate(f.ctx, "v", arc, {docs}, true);
    CHECK_EQ(rep.get("archived").asInt(0), 2);   // readme + notes
    CHECK_EQ(rep.get("folders").asInt(0), 2);   // docs + sub
    CHECK(rep.get("bytes").asNumber(0) > 0);

    // toc lists all four entries
    Json toc = f.access->archiveToc(f.ctx, arc);
    CHECK_EQ(toc.size(), size_t(4));
    bool sawReadme = false, sawSub = false;
    for (const auto& row : toc.array()) {
        if (row.get("name").asString() == "readme.md") sawReadme = true;
        if (row.get("name").asString() == "sub") sawSub = true;
    }
    CHECK(sawReadme);
    CHECK(sawSub);

    // extract into a fresh volume
    f.access->volumeCreate(f.ctx, "v2");
    Json ext = f.access->archiveExtract(f.ctx, "v2", arc, "0");
    CHECK_EQ(ext.get("errors").size(), size_t(0));
    CHECK_EQ(ext.get("extracted").asInt(0), 2);
    CHECK_EQ(ext.get("folders").asInt(0), 2);

    // verify tree structure and content in v2
    Json items = f.access->itemList(f.ctx, "v2", "0");
    CHECK_EQ(items.size(), size_t(1));
    std::string docs2 = items.array()[0].get("uid").asString();
    Json docsChildren = f.access->itemList(f.ctx, "v2", docs2);
    CHECK_EQ(docsChildren.size(), size_t(2));
    std::string readme2, sub2;
    for (const auto& it : docsChildren.array()) {
        if (it.get("name").asString() == "readme.md")
            readme2 = it.get("uid").asString();
        if (it.get("name").asString() == "sub")
            sub2 = it.get("uid").asString();
    }
    CHECK(!readme2.empty());
    CHECK(!sub2.empty());
    // content restored
    std::string body;
    f.access->itemGetContent(f.ctx, "v2", readme2,
                             [&body](const uint8_t* p, int64_t n) {
                                 body.append(reinterpret_cast<const char*>(p),
                                             static_cast<size_t>(n));
                             });
    CHECK_EQ(body, std::string("# hello"));
    // metadata restored
    Json meta2 = f.access->itemMeta(f.ctx, "v2", readme2);
    CHECK_EQ(meta2.get("title").asString(), std::string("My Readme"));
    // nested folder content
    Json subChildren = f.access->itemList(f.ctx, "v2", sub2);
    CHECK_EQ(subChildren.size(), size_t(1));
    CHECK_EQ(subChildren.array()[0].get("name").asString(),
             std::string("notes.txt"));
}

TEST(marc_add_appends_to_existing) {
    Fixture f;
    std::string a = f.put("a.txt", "0", "aaa");
    std::string b = f.put("b.txt", "0", "bbb");
    std::string arc = f.root + "/add.marc";
    Json rep = f.access->archiveCreate(f.ctx, "v", arc, {a}, false);
    CHECK_EQ(rep.get("archived").asInt(0), 1);
    // append b
    Json rep2 = f.access->archiveAdd(f.ctx, "v", arc, {b}, false);
    CHECK_EQ(rep2.get("archived").asInt(0), 1);
    // toc now has both
    Json toc = f.access->archiveToc(f.ctx, arc);
    CHECK_EQ(toc.size(), size_t(2));
    // re-adding an existing uid is a no-op
    Json rep3 = f.access->archiveAdd(f.ctx, "v", arc, {a}, false);
    CHECK_EQ(rep3.get("archived").asInt(0), 0);
    Json toc2 = f.access->archiveToc(f.ctx, arc);
    CHECK_EQ(toc2.size(), size_t(2));
}

TEST(marc_rejects_invalid_archive) {
    Fixture f;
    std::string bad = f.root + "/bad.marc";
    {
        std::ofstream out(bad, std::ios::binary);
        out << "not a marc archive at all";
    }
    bool threw = false;
    try {
        f.access->archiveToc(f.ctx, bad);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
    // extract of an invalid archive also fails cleanly
    bool threw2 = false;
    try {
        f.access->archiveExtract(f.ctx, "v", bad, "0");
    } catch (const Error&) {
        threw2 = true;
    }
    CHECK(threw2);
}

TEST(marc_extract_detects_hash_mismatch) {
    Fixture f;
    std::string uid = f.put("data.bin", "0", "original content");
    std::string arc = f.root + "/one.marc";
    f.access->archiveCreate(f.ctx, "v", arc, {uid}, false);
    // corrupt the archive: flip a content byte near the end (inside the
    // content region, not the magic). Find "original content" and flip it.
    std::vector<uint8_t> data;
    {
        std::ifstream in(arc, std::ios::binary);
        data.assign(std::istreambuf_iterator<char>(in),
                   std::istreambuf_iterator<char>());
    }
    // flip a byte inside the stored content ("original content"), which
    // the extractor must detect as a hash mismatch
    std::string needle = "original content";
    bool flipped = false;
    for (size_t i = 0; i + needle.size() <= data.size(); ++i) {
        if (std::memcmp(data.data() + i, needle.data(), needle.size()) == 0) {
            data[i + needle.size() - 1] = 'X';
            flipped = true;
            break;
        }
    }
    CHECK(flipped);
    {
        std::ofstream out(arc, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
    }
    f.access->volumeCreate(f.ctx, "v3");
    Json ext = f.access->archiveExtract(f.ctx, "v3", arc, "0");
    // the corrupted entry must be reported, not silently restored
    CHECK(ext.get("errors").size() > 0);
}

TEST(marc_extract_parent_remapping) {
    Fixture f;
    // archive a single file whose parent is the volume root
    std::string uid = f.put("loose.txt", "0", "loose");
    std::string arc = f.root + "/loose.marc";
    f.access->archiveCreate(f.ctx, "v", arc, {uid}, false);
    // extract into a subfolder of a fresh volume: the item's parent is
    // "0" which is not in the archive set as an item... parent "0" is
    // treated as in-archive (volume root), so it lands at v2 root
    f.access->volumeCreate(f.ctx, "v4");
    std::string folder = f.access->itemPutFolder(f.ctx, "v4", "0", "restored")
                             .get("uid").asString();
    Json ext = f.access->archiveExtract(f.ctx, "v4", arc, folder);
    CHECK_EQ(ext.get("errors").size(), size_t(0));
    Json children = f.access->itemList(f.ctx, "v4", folder);
    CHECK_EQ(children.size(), size_t(1));
    if (children.size() > 0)
        CHECK_EQ(children.array()[0].get("name").asString(),
                 std::string("loose.txt"));
}

TEST(marc_compressed_roundtrip) {
    Fixture f;
    // highly compressible content
    std::string big;
    for (int i = 0; i < 200; ++i) big += "the quick brown fox\n";
    std::string doc = f.put("doc.txt", "0", big);
    std::string plainArc = f.root + "/plain.marc";
    std::string zArc = f.root + "/z.marc";
    f.access->archiveCreate(f.ctx, "v", plainArc, {doc}, false);
    Json rep = f.access->archiveCreate(f.ctx, "v", zArc, {doc}, false, true);
    CHECK_EQ(rep.get("archived").asInt(0), 1);

    // the compressed archive is really compressed: MARCZ magic and a
    // smaller file than both the plain archive and the content
    std::ifstream z(zArc, std::ios::binary);
    char magic[6] = {};
    z.read(magic, 6);
    CHECK_EQ(std::string(magic, 6), std::string("MARCZ\n"));
    CHECK(std::filesystem::file_size(zArc) <
          std::filesystem::file_size(plainArc));
    CHECK(std::filesystem::file_size(zArc) < big.size());

    // toc and extract read it transparently
    Json toc = f.access->archiveToc(f.ctx, zArc);
    CHECK_EQ(toc.size(), size_t(1));
    CHECK_EQ(toc.array()[0].get("name").asString(), std::string("doc.txt"));
    f.access->volumeCreate(f.ctx, "zrestored");
    Json x = f.access->archiveExtract(f.ctx, "zrestored", zArc, "0");
    CHECK_EQ(x.get("errors").size(), size_t(0));
    std::string body;
    f.access->itemGetContent(f.ctx, "zrestored",
                             toc.array()[0].get("uid").asString(),
                             [&body](const uint8_t* p, int64_t n) {
                                 body.append(
                                     reinterpret_cast<const char*>(p),
                                     static_cast<size_t>(n));
                             });
    CHECK_EQ(body, big);
}

TEST(marc_compressed_add_and_format_interchange) {
    Fixture f;
    std::string a = f.put("a.txt", "0", "aaaaaaaaaaaaaaaaaaaaaaaa");
    std::string b = f.put("b.txt", "0", "bbbbbbbbbbbbbbbbbbbbbbbb");
    std::string arc = f.root + "/mix.marc";

    // plain archive, compressed append: the rewritten archive is
    // compressed and carries both entries
    f.access->archiveCreate(f.ctx, "v", arc, {a}, false);
    Json rep = f.access->archiveAdd(f.ctx, "v", arc, {b}, false, true);
    CHECK_EQ(rep.get("archived").asInt(0), 1);
    Json toc = f.access->archiveToc(f.ctx, arc);
    CHECK_EQ(toc.size(), size_t(2));

    // compressed archive, plain append: the rewrite is plain and
    // still carries everything
    std::string arc2 = f.root + "/mix2.marc";
    f.access->archiveCreate(f.ctx, "v", arc2, {a}, false, true);
    f.access->archiveAdd(f.ctx, "v", arc2, {b}, false);
    std::ifstream f2(arc2, std::ios::binary);
    char magic[6] = {};
    f2.read(magic, 6);
    CHECK_EQ(std::string(magic, 6), std::string("MARC1\n"));
    toc = f.access->archiveToc(f.ctx, arc2);
    CHECK_EQ(toc.size(), size_t(2));
}

TEST(marc_compression_without_compressor_reports_clear_error) {
    Fixture f;
    std::string a = f.put("a.txt", "0", "aaa");
    // an ArchiveService without a compressor refuses +z
    ArchiveService bare(f.sqlite, f.storage);
    bool invalid = false;
    try {
        bare.create("v", f.root + "/z.marc", {a}, false, true);
    } catch (const Error& e) {
        invalid = e.code() == Errc::Invalid;
    }
    CHECK(invalid);

    // and cannot read a compressed archive either
    std::string zArc = f.root + "/real.marc";
    f.access->archiveCreate(f.ctx, "v", zArc, {a}, false, true);
    invalid = false;
    try {
        bare.toc(zArc);
    } catch (const Error& e) {
        invalid = e.code() == Errc::Invalid;
    }
    CHECK(invalid);
}

int main() { return metatest::runAll("marc"); }
