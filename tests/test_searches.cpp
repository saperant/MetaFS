#include "TestMain.hpp"

#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 's', 'r', 'c', 'X', 'X', 'X', 'X', 'X',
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
        ctx.userId = 1;
        access->volumeCreate(ctx, "v");
    }
    std::string put(const std::string& name, const std::string& data) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), "");
        return meta.get("uid").asString();
    }
};

TEST(search_save_list_run_rm) {
    Fixture f;
    std::string a = f.put("a.txt", "aa");
    std::string b = f.put("b.txt", "bb");
    Json pa = Json::makeObject();
    pa.set("topic", "physics");
    f.access->itemMetaSet(f.ctx, "v", a, pa, {});
    Json pb = Json::makeObject();
    pb.set("topic", "history");
    f.access->itemMetaSet(f.ctx, "v", b, pb, {});
    Json saved = f.access->searchSave(
        f.ctx, "v", "mypapers", Json::parse("{\"topic\": \"physics\"}"), "",
        false);
    CHECK_EQ(saved.get("name").asString(), "mypapers");
    Json listed = f.access->searchList(f.ctx, "v");
    CHECK_EQ(listed.size(), static_cast<size_t>(1));
    CHECK_EQ(listed.array()[0].get("name").asString(), "mypapers");
    Json hits = f.access->searchRun(f.ctx, "v", "mypapers", 0, -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), "a.txt");
    CHECK(f.access->searchDelete(f.ctx, "v", "mypapers"));
    CHECK(!f.access->searchDelete(f.ctx, "v", "mypapers"));
    bool threw = false;
    try {
        f.access->searchRun(f.ctx, "v", "mypapers", 0, -1);
    } catch (const Error& e) {
        threw = e.code() == Errc::NoEntry;
    }
    CHECK(threw);
}

TEST(search_save_updates_existing) {
    Fixture f;
    f.access->searchSave(f.ctx, "v", "q", Json::parse("{\"a\": 1}"), "",
                         false);
    f.access->searchSave(f.ctx, "v", "q", Json::parse("{\"b\": 2}"), "",
                         false);
    Json listed = f.access->searchList(f.ctx, "v");
    CHECK_EQ(listed.size(), static_cast<size_t>(1));
    CHECK_EQ(listed.array()[0].get("query").get("b").asInt(0), 2);
}

TEST(search_name_conflict_across_users) {
    Fixture f;
    f.access->searchSave(f.ctx, "v", "shared", Json::parse("{\"a\": 1}"), "",
                         false);
    AuthContext other;
    other.username = "alice";
    other.userId = 7;
    bool denied = false;
    try {
        f.access->searchSave(other, "v", "shared",
                             Json::parse("{\"a\": 2}"), "", false);
    } catch (const Error& e) {
        denied = e.code() == Errc::Exists;
    }
    CHECK(denied);
    // each user can still run their own
    Json hits = f.access->searchRun(f.ctx, "v", "shared", 0, -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(0));
    bool threw = false;
    try {
        f.access->searchRun(other, "v", "shared", 0, -1);
    } catch (const Error& e) {
        threw = e.code() == Errc::NoEntry;
    }
    CHECK(threw);
}

TEST(search_run_enforces_caller_permissions) {
    Fixture f;
    std::string a = f.put("secret.txt", "s");
    Json patch = Json::makeObject();
    patch.set("mode", 384.0);  // 0600: owner-only
    f.access->itemMetaSet(f.ctx, "v", a, patch, {});
    Json q = Json::makeObject();
    q.set("topic", Json("classified"));
    Json pa = Json::makeObject();
    pa.set("topic", "classified");
    f.access->itemMetaSet(f.ctx, "v", a, pa, {});
    f.access->searchSave(f.ctx, "v", "priv", q, "", false);
    AuthContext other;
    other.username = "alice";
    other.userId = 7;
    // admin (owner) sees the item; alice does not, even though the
    // search was saved by the admin
    Json adminHits = f.access->searchRun(f.ctx, "v", "priv", 0, -1);
    CHECK_EQ(adminHits.size(), static_cast<size_t>(1));
    bool denied = false;
    try {
        f.access->searchRun(other, "v", "priv", 0, -1);
    } catch (const Error&) {
        denied = true;  // search is admin's; alice cannot run it at all
    }
    CHECK(denied);
}

TEST(search_run_uses_index_fast_path) {
    Fixture f;
    std::string a = f.put("a.txt", "aa");
    Json pa = Json::makeObject();
    pa.set("topic", "physics");
    f.access->itemMetaSet(f.ctx, "v", a, pa, {});
    f.access->volumeIndexAdd(f.ctx, "v", "topic");
    f.access->searchSave(f.ctx, "v", "indexed",
                         Json::parse("{\"topic\": \"physics\"}"), "", false);
    Json hits = f.access->searchRun(f.ctx, "v", "indexed", 0, -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), "a.txt");
}

TEST(search_save_rejects_bad_query) {
    Fixture f;
    bool threw = false;
    try {
        f.access->searchSave(f.ctx, "v", "bad", Json::parse("[1, 2]"), "",
                             false);
    } catch (const Error& e) {
        threw = e.code() == Errc::Invalid;
    }
    CHECK(threw);
    threw = false;
    try {
        f.access->searchSave(f.ctx, "v", "", Json::parse("{}"), "", false);
    } catch (const Error& e) {
        threw = e.code() == Errc::Invalid;
    }
    CHECK(threw);
}

TEST(search_volume_drop_cascades) {
    Fixture f;
    f.access->searchSave(f.ctx, "v", "q", Json::parse("{\"a\": 1}"), "",
                         false);
    f.access->volumeDrop(f.ctx, "v");
    f.access->volumeCreate(f.ctx, "v");
    CHECK_EQ(f.access->searchList(f.ctx, "v").size(),
             static_cast<size_t>(0));
}

}  // namespace

int main() { return metatest::runAll("searches"); }
