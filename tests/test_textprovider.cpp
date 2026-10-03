#include "TestMain.hpp"

#include "adapters/extractors/BuiltInTextProviders.hpp"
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

TEST(strip_html_removes_markup) {
    CHECK_EQ(extract::stripHtml("<html><body><p>hello &amp; world</p>"
                               "</body></html>"),
             std::string("hello & world"));
    // script and style blocks disappear entirely
    CHECK_EQ(extract::stripHtml("<p>before<script>var x = 1;"
                               "</script>after</p>"),
             std::string("beforeafter"));
    CHECK_EQ(extract::stripHtml("<style>body { color: red }</style>"
                               "<p>kept</p>"),
             std::string("kept"));
    // tag attributes and entities, whitespace collapsed
    CHECK_EQ(extract::stripHtml("<a href=\"x\">A&nbsp;B</a>   <b>C</b>"),
             std::string("A B C"));
    CHECK_EQ(extract::stripHtml("&#65;&#x42;"), std::string("AB"));
    // a span close tag must not end a script block
    CHECK_EQ(extract::stripHtml("<script>a</script><span>s</span>"),
             std::string("s"));
}

TEST(builtin_pdf_provider_overridable_command) {
    Fixture f;
    // hermetic test: METAFS_PDFTOTEXT replaces the pdftotext binary with
    // cat, so the raw content becomes the extracted text
    ::setenv("METAFS_PDFTOTEXT", "cat %f", 1);
    auto tp = extract::pdfTextProvider();
    ::unsetenv("METAFS_PDFTOTEXT");
    CHECK(tp != nullptr);
    CHECK(tp->applies("application/pdf"));
    CHECK(!tp->applies("image/png"));
    std::string content = "vapor barrier instructions";
    std::string text = tp->text(
        reinterpret_cast<const uint8_t*>(content.data()), content.size(),
        "application/pdf");
    CHECK_EQ(text, std::string("vapor barrier instructions"));
}

TEST(builtin_epub_provider_strips_html) {
    Fixture f;
    // hermetic test: METAFS_UNZIP replaces unzip with cat; the "epub"
    // content is raw XHTML that must be stripped before indexing
    ::setenv("METAFS_UNZIP", "cat %f", 1);
    auto tp = extract::epubTextProvider();
    ::unsetenv("METAFS_UNZIP");
    CHECK(tp != nullptr);
    CHECK(tp->applies("application/epub+zip"));
    std::string content =
        "<html><body><p>chapter one text</p></body></html>";
    std::string text = tp->text(
        reinterpret_cast<const uint8_t*>(content.data()), content.size(),
        "application/epub+zip");
    CHECK_EQ(text, std::string("chapter one text"));
}

TEST(builtin_providers_index_pdf_and_epub_fts) {
    Fixture f;
    // end to end through the AccessService FTS path with the built-in
    // providers wired the way LocalAccessApi wires them
    ::setenv("METAFS_PDFTOTEXT", "cat %f", 1);
    ::setenv("METAFS_UNZIP", "cat %f", 1);
    f.access->setTextProvider(extract::defaultTextProviders(nullptr));
    ::unsetenv("METAFS_PDFTOTEXT");
    ::unsetenv("METAFS_UNZIP");
    f.put("paper.pdf", "the vapor barrier study", "application/pdf");
    f.put("book.epub", "<p>the vapor barrier chapter</p>",
          "application/epub+zip");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "vapor").size(),
             static_cast<size_t>(2));
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "barrier").size(),
             static_cast<size_t>(2));
    // markup words are not indexed from the epub
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "html").size(),
             static_cast<size_t>(0));
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "chapter").size(),
             static_cast<size_t>(1));
}

TEST(composite_provider_precedence) {
    Fixture f;
    // an admin provider wins over the built-ins for its mimes; the
    // built-ins still serve other mimes
    ::setenv("METAFS_PDFTOTEXT", "cat %f", 1);
    ::setenv("METAFS_UNZIP", "cat %f", 1);
    auto admin = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"}, "printf 'admin text'");
    f.access->setTextProvider(extract::defaultTextProviders(admin));
    ::unsetenv("METAFS_PDFTOTEXT");
    ::unsetenv("METAFS_UNZIP");
    f.put("a.pdf", "ignored raw pdf content", "application/pdf");
    f.put("b.epub", "<p>epub words</p>", "application/epub+zip");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "admin").size(),
             static_cast<size_t>(1));
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "ignored").size(),
             static_cast<size_t>(0));
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "epub").size(),
             static_cast<size_t>(1));
}

TEST(composite_provider_falls_through_on_empty) {
    // a provider that yields nothing must not shadow the next one
    // (e.g. a scanned PDF with no text layer before an OCR fallback)
    auto miss = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"}, "true");
    auto hit = std::make_shared<extract::CommandTextProvider>(
        std::vector<std::string>{"application/pdf"}, "printf 'found it'");
    extract::CompositeTextProvider comp({miss, hit});
    std::string content = "binary";
    std::string text = comp.text(
        reinterpret_cast<const uint8_t*>(content.data()), content.size(),
        "application/pdf");
    CHECK_EQ(text, std::string("found it"));
}

TEST(builtin_office_provider_strips_xml) {
    // hermetic test: METAFS_UNZIP as a full template (cat %f) feeds the
    // document XML through the same strip-the-markup pipeline
    ::setenv("METAFS_UNZIP", "cat %f", 1);
    auto tp = extract::officeTextProvider();
    ::unsetenv("METAFS_UNZIP");
    CHECK(tp != nullptr);
    const std::string mime =
        "application/vnd.openxmlformats-officedocument"
        ".wordprocessingml.document";
    CHECK(tp->applies(mime));
    std::string content =
        "<w:document><w:body><w:p>quarterly report numbers</w:p>"
        "</w:body></w:document>";
    std::string text = tp->text(
        reinterpret_cast<const uint8_t*>(content.data()), content.size(),
        mime);
    CHECK_EQ(text, std::string("quarterly report numbers"));
}

TEST(builtin_office_provider_indexes_docx_fts) {
    Fixture f;
    ::setenv("METAFS_UNZIP", "cat %f", 1);
    f.access->setTextProvider(extract::defaultTextProviders(nullptr));
    ::unsetenv("METAFS_UNZIP");
    f.put("report.docx",
          "<w:document><w:body><w:p>the quarterly memo text</w:p>"
          "</w:body></w:document>",
          "application/vnd.openxmlformats-officedocument"
          ".wordprocessingml.document");
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "memo").size(),
             static_cast<size_t>(1));
    // the markup itself is not indexed ("document"/"body" appear only
    // as element names here)
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "document").size(),
             static_cast<size_t>(0));
    CHECK_EQ(f.access->itemFullTextSearch(f.ctx, "v", "body").size(),
             static_cast<size_t>(0));
}

TEST(builtin_office_provider_whole_families) {
    // the whole OOXML/ODF families are indexed: macro-enabled files,
    // templates, drawings, formulas; the Base database (binary
    // content) stays metadata-only
    ::setenv("METAFS_UNZIP", "cat %f", 1);
    auto tp = extract::officeTextProvider();
    ::unsetenv("METAFS_UNZIP");
    CHECK(tp != nullptr);
    CHECK(tp->applies("application/vnd.openxmlformats-officedocument"
                     ".wordprocessingml.document.macroEnabled.12"));
    CHECK(tp->applies("application/vnd.openxmlformats-officedocument"
                     ".wordprocessingml.template"));
    CHECK(tp->applies("application/vnd.openxmlformats-officedocument"
                     ".spreadsheetml.sheet.macroEnabled.12"));
    CHECK(tp->applies("application/vnd.openxmlformats-officedocument"
                     ".spreadsheetml.template"));
    CHECK(tp->applies("application/vnd.openxmlformats-officedocument"
                     ".presentationml.presentation.macroEnabled.12"));
    CHECK(tp->applies("application/vnd.openxmlformats-officedocument"
                     ".presentationml.template"));
    CHECK(tp->applies("application/vnd.oasis.opendocument.text-template"));
    CHECK(tp->applies("application/vnd.oasis.opendocument.spreadsheet"));
    CHECK(tp->applies("application/vnd.oasis.opendocument"
                     ".presentation-template"));
    CHECK(tp->applies("application/vnd.oasis.opendocument.graphics"));
    CHECK(tp->applies("application/vnd.oasis.opendocument.graphics-template"));
    CHECK(tp->applies("application/vnd.oasis.opendocument.formula"));
    CHECK(!tp->applies("application/vnd.oasis.opendocument.database"));
}

}  // namespace

int main() { return metatest::runAll("textprovider"); }
