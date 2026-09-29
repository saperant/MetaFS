#include "TestMain.hpp"

#include "adapters/extractors/CommandTextProvider.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"

#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 't', 'x', 't', 'X', 'X', 'X', 'X', 'X',
                          'X', '\0'};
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
        ctx.username = "admin";
        ctx.isAdmin = true;
        access->volumeCreate(ctx, "v");
    }
    std::string put(const std::string& name, const std::string& data,
                    const std::string& mime) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), mime);
        return meta.get("uid").asString();
    }
};

TEST(text_provider_indexes_non_text) {
    Fixture f;
    // Stub provider: any application/pdf item "contains" a fixed phrase.
    auto tp = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"},
        "printf 'scanned tax document receipt\\n'");
    f.access->setTextProvider(tp);
    f.put("scan.pdf", "%PDF-1.4 fake", "application/pdf");
    Json hits = f.access->itemFullTextSearch(f.ctx, "v", "receipt");
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), "scan.pdf");
    hits = f.access->itemFullTextSearch(f.ctx, "v", "scanned");
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
}

TEST(text_provider_not_indexed_without_provider) {
    Fixture f;
    f.put("scan.pdf", "%PDF-1.4 fake", "application/pdf");
    Json hits = f.access->itemFullTextSearch(f.ctx, "v", "receipt");
    CHECK_EQ(hits.size(), static_cast<size_t>(0));
}

TEST(text_provider_mime_scoped) {
    Fixture f;
    auto tp = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"},
        "printf 'pdf only text\\n'");
    f.access->setTextProvider(tp);
    f.put("a.pdf", "pdf", "application/pdf");
    f.put("b.png", "png", "image/png");
    Json pdfHits = f.access->itemFullTextSearch(f.ctx, "v", "only");
    CHECK_EQ(pdfHits.size(), static_cast<size_t>(1));
    // "pdf" matches only the indexed PDF item; b.png is not indexed
    Json pdfWordHits = f.access->itemFullTextSearch(f.ctx, "v", "pdf");
    CHECK_EQ(pdfWordHits.size(), static_cast<size_t>(1));
    CHECK_EQ(pdfWordHits.array()[0].get("name").asString(), "a.pdf");
}

TEST(text_provider_wildcard_pattern) {
    Fixture f;
    auto tp = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"image/*"},
        "printf 'described image content\\n'");
    f.access->setTextProvider(tp);
    f.put("a.png", "png", "image/png");
    f.put("b.jpg", "jpg", "image/jpeg");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "described").size(),
             static_cast<size_t>(2));
}

TEST(text_provider_percent_file_placeholder) {
    Fixture f;
    // The provider reads the item content from the %f temp file.
    auto tp = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/octet-stream"}, "cat %f");
    f.access->setTextProvider(tp);
    f.put("blob.bin", "binary searchable words", "application/octet-stream");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "searchable").size(),
             static_cast<size_t>(1));
}

TEST(text_provider_env_parse) {
    // textProviderFromEnv parses "METAFS_TEXT_CMD=<patterns>:<command>".
    ::setenv("METAFS_TEXT_CMD",
             "application/pdf:printf 'env configured text\\n'", 1);
    auto tp = extract::textProviderFromEnv();
    CHECK(tp != nullptr);
    if (tp) {
        CHECK(tp->applies("application/pdf"));
        CHECK(!tp->applies("image/png"));
        Fixture f;
        f.access->setTextProvider(tp);
        f.put("scan.pdf", "%PDF-1.4", "application/pdf");
        CHECK_EQ(
            f.access->itemFullTextSearch(f.ctx, "v", "configured").size(),
            static_cast<size_t>(1));
    }
    ::setenv("METAFS_TEXT_CMD", "", 1);
    CHECK(extract::textProviderFromEnv() == nullptr);
    ::unsetenv("METAFS_TEXT_CMD");
}

TEST(text_provider_empty_output_not_indexed) {
    Fixture f;
    auto tp = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"}, "true");
    f.access->setTextProvider(tp);
    f.put("scan.pdf", "%PDF-1.4", "application/pdf");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "anything").size(),
             static_cast<size_t>(0));
}

TEST(text_provider_rerun_replaces_index) {
    Fixture f;
    auto tp = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"},
        "printf 'firstphrase\\n'");
    f.access->setTextProvider(tp);
    f.put("scan.pdf", "%PDF-1.4", "application/pdf");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "firstphrase").size(),
             static_cast<size_t>(1));
    // re-put with a provider that yields different words: old words gone
    auto tp2 = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"},
        "printf 'secondphrase\\n'");
    f.access->setTextProvider(tp2);
    f.put("scan.pdf", "%PDF-1.4 v2", "application/pdf");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "firstphrase").size(),
             static_cast<size_t>(0));
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "secondphrase").size(),
             static_cast<size_t>(1));
}

}  // namespace

int main() { return metatest::runAll("textprovider"); }
