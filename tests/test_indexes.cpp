#include "TestMain.hpp"

#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"

#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'i', 'd', 'x', 'X', 'X', 'X', 'X', 'X',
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
    std::string put(const std::string& name, const std::string& data) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), "");
        return meta.get("uid").asString();
    }
    void setMeta(const std::string& uid, const std::string& key,
                 const std::string& value) {
        Json patch = Json::makeObject();
        patch.set(key, Json(value));
        access->itemMetaSet(ctx, "v", uid, patch, {});
    }
};

TEST(index_create_list_drop) {
    Fixture f;
    Json r = f.access->volumeIndexAdd(f.ctx, "v", "topic");
    CHECK_EQ(r.get("key").asString(""), "topic");
    CHECK_EQ(r.get("index").asString(), "idx_v_topic");
    Json listed = f.access->volumeIndexList(f.ctx, "v");
    CHECK_EQ(listed.size(), static_cast<size_t>(1));
    CHECK_EQ(listed.array()[0].asString(), "idx_v_topic");
    Json dropped = f.access->volumeIndexDrop(f.ctx, "v", "topic");
    CHECK(dropped.asBool(false));
    CHECK_EQ(f.access->volumeIndexList(f.ctx, "v").size(),
             static_cast<size_t>(0));
    bool threw = false;
    try {
        f.access->volumeIndexDrop(f.ctx, "v", "topic");
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(index_dotted_key) {
    Fixture f;
    Json r = f.access->volumeIndexAdd(f.ctx, "v", "image.width");
    CHECK_EQ(r.get("index").asString(), "idx_v_image_width");
    CHECK_EQ(f.access->volumeIndexList(f.ctx, "v").array()[0].asString(),
             "idx_v_image_width");
    CHECK(f.access->volumeIndexDrop(f.ctx, "v", "image.width").asBool(false));
}

TEST(index_find_uses_fast_path) {
    Fixture f;
    std::string a = f.put("a.txt", "aa");
    std::string b = f.put("b.txt", "bb");
    std::string c = f.put("c.txt", "cc");
    f.setMeta(a, "topic", "physics");
    f.setMeta(b, "topic", "history");
    f.setMeta(c, "topic", "physics");
    f.access->volumeIndexAdd(f.ctx, "v", "topic");
    Json hits = f.access->itemFind(
        f.ctx, "v", Json::parse("{\"topic\": \"physics\"}"), "", false, 0,
        -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(2));
    std::set<std::string> names;
    for (const auto& h : hits.array())
        names.insert(h.get("name").asString());
    CHECK(names.count("a.txt") > 0);
    CHECK(names.count("c.txt") > 0);
    CHECK(names.count("b.txt") == 0);
    // trashed items are never returned even through the index
    f.access->itemRm(f.ctx, "v", a);
    Json hits2 = f.access->itemFind(
        f.ctx, "v", Json::parse("{\"topic\": \"physics\"}"), "", false, 0,
        -1);
    CHECK_EQ(hits2.size(), static_cast<size_t>(1));
    CHECK_EQ(hits2.array()[0].get("name").asString(), "c.txt");
}

TEST(index_find_numeric_value) {
    Fixture f;
    std::string a = f.put("a.txt", "aa");
    Json patch = Json::makeObject();
    patch.set("width", 800.0);
    f.access->itemMetaSet(f.ctx, "v", a, patch, {});
    f.access->volumeIndexAdd(f.ctx, "v", "width");
    Json hits = f.access->itemFind(
        f.ctx, "v", Json::parse("{\"width\": 800}"), "", false, 0, -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), "a.txt");
}

TEST(index_find_without_index_still_works) {
    Fixture f;
    std::string a = f.put("a.txt", "aa");
    f.setMeta(a, "topic", "physics");
    // no index created: itemsByKey returns nullopt, full scan fallback
    Json hits = f.access->itemFind(
        f.ctx, "v", Json::parse("{\"topic\": \"physics\"}"), "", false, 0,
        -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), "a.txt");
}

TEST(index_find_operator_query_uses_scan) {
    Fixture f;
    std::string a = f.put("a.txt", "aa");
    f.setMeta(a, "topic", "physics");
    f.access->volumeIndexAdd(f.ctx, "v", "topic");
    Json hits = f.access->itemFind(
        f.ctx, "v",
        Json::parse("{\"topic\": {\"$regex\": \"phys\"}}"), "", false, 0, -1);
    CHECK_EQ(hits.size(), static_cast<size_t>(1));
}

TEST(index_invalid_key_rejected) {
    Fixture f;
    bool threw = false;
    try {
        f.access->volumeIndexAdd(f.ctx, "v", "top; DROP TABLE items");
    } catch (const Error& e) {
        threw = e.code() == Errc::Invalid;
    }
    CHECK(threw);
}

TEST(index_owner_or_admin_only) {
    Fixture f;
    f.access->volumeIndexAdd(f.ctx, "v", "topic");
    AuthContext other;
    other.username = "alice";
    other.userId = 7;
    bool denied = false;
    try {
        f.access->volumeIndexAdd(other, "v", "topic");
    } catch (const Error& e) {
        denied = e.code() == Errc::Permission;
    }
    CHECK(denied);
    denied = false;
    try {
        f.access->volumeIndexDrop(other, "v", "topic");
    } catch (const Error& e) {
        denied = e.code() == Errc::Permission;
    }
    CHECK(denied);
}

TEST(index_drop_volume_drops_indexes) {
    Fixture f;
    f.access->volumeIndexAdd(f.ctx, "v", "topic");
    CHECK_EQ(f.access->volumeIndexList(f.ctx, "v").size(),
             static_cast<size_t>(1));
    f.access->volumeCreate(f.ctx, "v2");
    f.access->volumeIndexAdd(f.ctx, "v2", "topic");
    f.access->volumeDrop(f.ctx, "v");
    f.access->volumeCreate(f.ctx, "v");
    CHECK_EQ(f.access->volumeIndexList(f.ctx, "v").size(),
             static_cast<size_t>(0));
}

}  // namespace

int main() { return metatest::runAll("indexes"); }
