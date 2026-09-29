#include "TestMain.hpp"
#include "adapters/extractors/CommandCitationProvider.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'c', 'i', 't', 'e', 'X', 'X', 'X', 'X',
                          'X', 'X', '\0'};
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
    std::string put(const std::string& name, const std::string& data) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()),
                                    "application/pdf");
        return meta.get("uid").asString();
    }
};

const char* kStub =
    "printf '{\"doi\":\"10.1000/example\",\"title\":\"A Study\","
    "\"authors\":[\"A. Author\"],\"year\":2024}'";

}  // namespace

TEST(cite_merges_citation_metadata) {
    Fixture f;
    f.access->setCitationProvider(
        std::make_shared<extract::CommandCitationProvider>(kStub));
    std::string uid = f.put("paper.pdf", "%PDF-1.4");
    Json meta = f.access->itemCite(f.ctx, "v", uid, "10.1000/example");
    Json cite = meta.get("citation");
    CHECK_EQ(cite.get("doi").asString(), "10.1000/example");
    CHECK_EQ(cite.get("title").asString(), "A Study");
    CHECK_EQ(cite.get("year").asNumber(0), 2024);
}

TEST(cite_re_runs_merge) {
    Fixture f;
    f.access->setCitationProvider(
        std::make_shared<extract::CommandCitationProvider>(kStub));
    std::string uid = f.put("paper.pdf", "%PDF-1.4");
    f.access->itemCite(f.ctx, "v", uid, "10.1000/example");
    f.access->setCitationProvider(
        std::make_shared<extract::CommandCitationProvider>(
            "printf '{\"citedBy\":7}'"));
    Json meta = f.access->itemCite(f.ctx, "v", uid, "10.1000/example");
    Json cite = meta.get("citation");
    CHECK_EQ(cite.get("doi").asString(), "10.1000/example");
    CHECK_EQ(cite.get("citedBy").asNumber(0), 7);
}

TEST(cite_without_provider_fails) {
    Fixture f;
    std::string uid = f.put("paper.pdf", "%PDF-1.4");
    bool threw = false;
    try {
        f.access->itemCite(f.ctx, "v", uid, "10.1000/example");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(cite_unresolved_identifier_fails) {
    Fixture f;
    f.access->setCitationProvider(
        std::make_shared<extract::CommandCitationProvider>("printf 'null'"));
    std::string uid = f.put("paper.pdf", "%PDF-1.4");
    bool threw = false;
    try {
        f.access->itemCite(f.ctx, "v", uid, "10.9999/missing");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(cite_empty_identifier_fails) {
    Fixture f;
    f.access->setCitationProvider(
        std::make_shared<extract::CommandCitationProvider>(kStub));
    std::string uid = f.put("paper.pdf", "%PDF-1.4");
    bool threw = false;
    try {
        f.access->itemCite(f.ctx, "v", uid, "");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(cite_provider_identifier_placeholder) {
    Fixture f;
    f.access->setCitationProvider(
        std::make_shared<extract::CommandCitationProvider>(
            "case %i in 10.1000/*) printf '{\"resolved\":true}';; "
            "*) printf 'null';; esac"));
    std::string uid = f.put("paper.pdf", "%PDF-1.4");
    Json meta = f.access->itemCite(f.ctx, "v", uid, "10.1000/example");
    CHECK_EQ(meta.get("citation").get("resolved").asBool(), true);
}

int main() { return metatest::runAll("cite"); }
