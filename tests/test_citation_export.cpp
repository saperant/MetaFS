#include "TestMain.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/citation/CitationFormat.hpp"
#include "core/entities/Errors.hpp"
#include "core/usecases/AccessService.hpp"
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'c', 'i', 't', 'e', 'x', 'X', 'X', 'X',
                          'X', 'X', 'X', '\0'};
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

    std::string put(const std::string& name) {
        // distinct content per name: uids are content hashes, so equal
        // payloads would collapse the two items into one
        std::string data = "%PDF\n" + name;
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()),
                                    "application/pdf");
        return meta.get("uid").asString();
    }

    void setCitation(const std::string& uid, const std::string& json) {
        Json patch = Json::makeObject();
        patch.set("citation", Json::parse(json));
        access->itemMetaSet(ctx, "v", uid, patch, {});
    }
};

// true when `haystack` contains `needle` (line-wise checks are easier
// to read than full-string equality for generated output)
bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

}  // namespace

// ---- pure translator -------------------------------------------------------

TEST(citation_csl_record_from_provider_fields) {
    Json meta = Json::parse(R"({
        "name": "paper.pdf",
        "citation": {
            "type": "journal-article",
            "title": "A Study of Metadata",
            "authors": ["Müller, René K.", "Jane Doe"],
            "year": 2024,
            "doi": "10.1000/example",
            "journal": "Journal of Filesystems",
            "volume": "12",
            "issue": "3",
            "pages": "45--61",
            "publisher": "ACM",
            "url": "https://example.org/paper"
        }
    })");
    Json rec = citation::cslRecord("uid0", meta);
    CHECK_EQ(rec.get("id").asString(), std::string("uid0"));
    CHECK_EQ(rec.get("type").asString(), std::string("article-journal"));
    CHECK_EQ(rec.get("title").asString(),
             std::string("A Study of Metadata"));
    Json authors = rec.get("author");
    CHECK_EQ(authors.size(), size_t(2));
    // "Family, Given" form
    CHECK_EQ(authors.array()[0].get("family").asString(),
             std::string("Müller"));
    CHECK_EQ(authors.array()[0].get("given").asString(),
             std::string("René K."));
    // "Given Family" form (last space splits)
    CHECK_EQ(authors.array()[1].get("family").asString(),
             std::string("Doe"));
    CHECK_EQ(authors.array()[1].get("given").asString(),
             std::string("Jane"));
    CHECK_EQ(rec.get("issued").getPath("date-parts").array()[0]
                 .array()[0]
                 .asString(),
             std::string("2024"));
    CHECK_EQ(rec.get("DOI").asString(), std::string("10.1000/example"));
    CHECK_EQ(rec.get("container-title").asString(),
             std::string("Journal of Filesystems"));
    CHECK_EQ(rec.get("volume").asString(), std::string("12"));
    CHECK_EQ(rec.get("issue").asString(), std::string("3"));
    CHECK_EQ(rec.get("page").asString(), std::string("45--61"));
    CHECK_EQ(rec.get("publisher").asString(), std::string("ACM"));
    CHECK_EQ(rec.get("URL").asString(), std::string("https://example.org/paper"));
}

TEST(citation_csl_type_inference_and_passthrough) {
    // provider emits a CSL type verbatim: kept as-is
    Json conference = Json::parse(
        R"({"citation": {"type": "paper-conference", "title": "T"}})");
    CHECK_EQ(citation::cslRecord("u", conference).get("type").asString(),
             std::string("paper-conference"));
    // plain words map to CSL types
    Json book = Json::parse(R"({"citation": {"type": "book", "title": "B"}})");
    CHECK_EQ(citation::cslRecord("u", book).get("type").asString(),
             std::string("book"));
    Json thesis = Json::parse(
        R"({"citation": {"type": "phdthesis", "title": "P"}})");
    CHECK_EQ(citation::cslRecord("u", thesis).get("type").asString(),
             std::string("thesis"));
    // unknown word falls back to article-journal; no type at all too
    Json unknown = Json::parse(
        R"({"citation": {"type": "poem", "title": "X"}})");
    CHECK_EQ(citation::cslRecord("u", unknown).get("type").asString(),
             std::string("article-journal"));
    Json bare = Json::parse(R"({"name": "f.txt"})");
    CHECK_EQ(citation::cslRecord("u", bare).get("type").asString(),
             std::string("article-journal"));
}

TEST(citation_csl_fallbacks_and_omissions) {
    // top-level keys are used when there is no citation object
    Json top = Json::parse(R"({"title": "Top-level Title", "doi": "10.1/x"})");
    Json rec = citation::cslRecord("u", top);
    CHECK_EQ(rec.get("title").asString(), std::string("Top-level Title"));
    CHECK_EQ(rec.get("DOI").asString(), std::string("10.1/x"));
    // citation.* wins over a same-named top-level key
    Json both = Json::parse(
        R"({"title": "wrong", "citation": {"title": "right"}})");
    CHECK_EQ(citation::cslRecord("u", both).get("title").asString(),
             std::string("right"));
    // title falls back to the item name; no author/year -> omitted
    Json bare = Json::parse(R"({"name": "report.pdf"})");
    rec = citation::cslRecord("u", bare);
    CHECK_EQ(rec.get("title").asString(), std::string("report.pdf"));
    CHECK(rec.get("author").isNull());
    CHECK(rec.get("issued").isNull());
    CHECK(rec.get("DOI").isNull());
    // year can be parsed out of a full date
    Json dated = Json::parse(
        R"({"citation": {"date": "2023-05-11", "title": "D"}})");
    CHECK_EQ(citation::cslRecord("u", dated)
                 .get("issued")
                 .getPath("date-parts")
                 .array()[0]
                 .array()[0]
                 .asString(),
             std::string("2023"));
}

TEST(citation_bibtex_entry_generation) {
    Json meta = Json::parse(R"({
        "citation": {
            "title": "A {Study} of Metadata",
            "authors": ["Müller, René K.", "Jane Doe"],
            "year": 2024,
            "journal": "Journal of Filesystems",
            "volume": 12,
            "doi": "10.1000/example"
        }
    })");
    std::string bib = citation::bibtex("uid0", meta);
    // non-ASCII bytes of "Müller" are dropped by key sanitization: keys
    // just have to be valid and unique
    CHECK(contains(bib, "@article{mller2024,"));
    CHECK(contains(bib, "title = {A \\{Study\\} of Metadata},"));
    CHECK(contains(bib, "author = {Müller, René K. and Doe, Jane},"));
    CHECK(contains(bib, "year = {2024},"));
    CHECK(contains(bib, "journal = {Journal of Filesystems},"));
    CHECK(contains(bib, "volume = {12},"));
    // doi is the last field: no trailing comma
    CHECK(contains(bib, "doi = {10.1000/example}\n}"));
    // the entry is closed and the last field has no trailing comma
    size_t close = bib.rfind("}\n");
    CHECK(close != std::string::npos);
    CHECK(bib.substr(0, close).find(",\n}") == std::string::npos);
}

TEST(citation_bibtex_type_and_key_variants) {
    // conference papers export as @inproceedings with booktitle
    Json conf = Json::parse(R"({
        "citation": {"type": "conference", "title": "C",
                     "authors": ["Alice Author"], "year": 2022,
                     "venue": "HotOS '22"}
    })");
    std::string bib = citation::bibtex("u", conf);
    CHECK(contains(bib, "@inproceedings{author2022,"));
    // booktitle is the last field here: no trailing comma
    CHECK(contains(bib, "booktitle = {HotOS '22}\n}"));
    CHECK(!contains(bib, "journal ="));

    // books: @book, no booktitle
    Json book = Json::parse(R"({
        "citation": {"type": "book", "title": "B",
                     "authors": ["Alice Author"], "year": 2001,
                     "publisher": "MIT Press"}
    })");
    bib = citation::bibtex("u", book);
    CHECK(contains(bib, "@book{author2001,"));
    CHECK(contains(bib, "publisher = {MIT Press}\n}"));
    CHECK(!contains(bib, "booktitle ="));

    // no author: the key falls back to the uid (sanitized), so it stays
    // unique instead of colliding on the bare year
    Json noauth = Json::parse(
        R"({"citation": {"title": "Anonymous", "year": 1999}})");
    std::string key = citation::bibtexKey("abc123def456", noauth);
    CHECK_EQ(key, std::string("abc123def456"));

    // nothing at all: still a key
    Json nothing = Json::makeObject();
    CHECK(!citation::bibtexKey("zzz9", nothing).empty());
}

TEST(citation_csl_author_objects_pass_through) {
    Json meta = Json::parse(R"({
        "citation": {"authors": [
            {"family": "Müller", "given": "René K."},
            {"literal": "MetaFS Collective"}
        ]}
    })");
    std::vector<citation::Name> names =
        citation::parseAuthors(meta.getPath("citation.authors"));
    CHECK_EQ(names.size(), size_t(2));
    CHECK_EQ(names[0].family, std::string("Müller"));
    CHECK_EQ(names[0].given, std::string("René K."));
    CHECK_EQ(names[1].literal, std::string("MetaFS Collective"));
    // the literal name survives into the CSL record
    Json rec = citation::cslRecord("u", meta);
    CHECK_EQ(rec.get("author").array()[1].get("literal").asString(),
             std::string("MetaFS Collective"));
    // ... and into the BibTeX author line as-is
    std::string bib = citation::bibtex("u", meta);
    CHECK(contains(bib, "author = {Müller, René K. and MetaFS Collective}"));
}

// ---- AccessService batch export --------------------------------------------

TEST(citation_export_service_formats) {
    Fixture f;
    std::string a = f.put("paper.pdf");
    std::string b = f.put("book.pdf");
    f.setCitation(a, R"({"title": "Paper", "authors": ["Ann Author"],
                         "year": 2024, "type": "article"})");
    f.setCitation(b, R"({"title": "Book", "authors": ["Bob Binder"],
                         "year": 2010, "type": "book"})");

    Json csl = f.access->itemExportCitation(f.ctx, "v", {a, b}, "csl");
    CHECK_EQ(csl.get("format").asString(), std::string("csl"));
    CHECK_EQ(csl.get("count").asInt(0), int64_t(2));
    Json records = Json::parse(csl.get("output").asString());
    CHECK_EQ(records.size(), size_t(2));
    CHECK_EQ(records.array()[0].get("type").asString(),
             std::string("article-journal"));
    CHECK_EQ(records.array()[1].get("type").asString(), std::string("book"));

    Json bib = f.access->itemExportCitation(f.ctx, "v", {a, b}, "bibtex");
    CHECK_EQ(bib.get("count").asInt(0), int64_t(2));
    std::string out = bib.get("output").asString();
    CHECK(contains(out, "@article{author2024,"));
    CHECK(contains(out, "@book{binder2010,"));
}

TEST(citation_export_service_errors) {
    Fixture f;
    std::string a = f.put("paper.pdf");
    f.setCitation(a, R"({"title": "Paper"})");

    bool badFormat = false;
    try {
        f.access->itemExportCitation(f.ctx, "v", {a}, "ris");
    } catch (const Error& e) {
        badFormat = e.code() == Errc::Invalid;
    }
    CHECK(badFormat);

    bool empty = false;
    try {
        f.access->itemExportCitation(f.ctx, "v", {}, "csl");
    } catch (const Error& e) {
        empty = e.code() == Errc::Invalid;
    }
    CHECK(empty);

    bool missing = false;
    try {
        f.access->itemExportCitation(f.ctx, "v",
                                     {a, std::string(64, '0')}, "csl");
    } catch (const Error& e) {
        missing = e.code() == Errc::NoEntry;
    }
    CHECK(missing);
}

int main() { return metatest::runAll("citation export"); }
