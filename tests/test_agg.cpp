#include "TestMain.hpp"

#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'a', 'g', 'g', 'X', 'X', 'X', 'X', 'X',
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
        access = std::make_shared<AccessService>(
            sqlite, sqlite, storage, std::make_shared<crypto::OpenSslCrypto>());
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
    void tag(const std::string& uid, const std::vector<std::string>& tags) {
        Json arr = Json::makeArray();
        for (const auto& t : tags) arr.push(Json(t));
        Json patch = Json::makeObject();
        patch.setPath("tags", arr);
        access->itemMetaSet(ctx, "v", uid, patch, {});
    }
};

TEST(agg_match_and_group_count) {
    Fixture f;
    f.put("a.txt", "hello");
    f.put("b.txt", "world");
    Json pipe = Json::parse(
        "[{\"$match\": {\"name\": {\"$regex\": \".\"}}},"
        "{\"$group\": {\"_id\": \"$name\", \"count\": {\"$sum\": 1}}}]");
    Json out = f.access->itemAggregate(f.ctx, "v", pipe);
    CHECK_EQ(out.size(), static_cast<size_t>(2));
    bool sawA = false;
    bool sawB = false;
    for (const auto& g : out.array()) {
        if (g.get("_id").asString("") == "a.txt") {
            CHECK_EQ(g.get("count").asInt(0), 1);
            sawA = true;
        }
        if (g.get("_id").asString("") == "b.txt") {
            CHECK_EQ(g.get("count").asInt(0), 1);
            sawB = true;
        }
    }
    CHECK(sawA);
    CHECK(sawB);
}

TEST(agg_group_sum_and_avg) {
    Fixture f;
    Json m1 = Json::makeObject();
    m1.set("topic", "physics");
    m1.set("size", 100.0);
    f.access->itemMetaSet(f.ctx, "v", f.put("p1.pdf", "x"), m1, {});
    Json m2 = Json::makeObject();
    m2.set("topic", "physics");
    m2.set("size", 300.0);
    f.access->itemMetaSet(f.ctx, "v", f.put("p2.pdf", "yy"), m2, {});
    Json m3 = Json::makeObject();
    m3.set("topic", "history");
    m3.set("size", 50.0);
    f.access->itemMetaSet(f.ctx, "v", f.put("h.pdf", "z"), m3, {});
    Json pipe = Json::parse(
        "[{\"$group\": {\"_id\": \"$topic\", \"total\": {\"$sum\": \"$size\"},"
        " \"mean\": {\"$avg\": \"$size\"}}},"
        "{\"$sort\": {\"_id\": 1}}]");
    Json out = f.access->itemAggregate(f.ctx, "v", pipe);
    CHECK_EQ(out.size(), static_cast<size_t>(2));
    CHECK_EQ(out.array()[0].get("_id").asString(""), "history");
    CHECK_EQ(out.array()[0].get("total").asInt(0), 50);
    CHECK_EQ(out.array()[0].get("mean").asInt(0), 50);
    CHECK_EQ(out.array()[1].get("_id").asString(""), "physics");
    CHECK_EQ(out.array()[1].get("total").asInt(0), 400);
    CHECK_EQ(out.array()[1].get("mean").asInt(0), 200);
}

TEST(agg_unwind_tags) {
    Fixture f;
    std::string u1 = f.put("sun.txt", "s");
    std::string u2 = f.put("moon.txt", "m");
    f.tag(u1, {"star", "hot"});
    f.tag(u2, {"star"});
    Json pipe = Json::parse(
        "[{\"$unwind\": \"$tags\"},"
        "{\"$group\": {\"_id\": \"$tags\", \"count\": {\"$sum\": 1}}},"
        "{\"$sort\": {\"_id\": 1}}]");
    Json out = f.access->itemAggregate(f.ctx, "v", pipe);
    CHECK_EQ(out.size(), static_cast<size_t>(2));
    CHECK_EQ(out.array()[0].get("_id").asString(""), "hot");
    CHECK_EQ(out.array()[0].get("count").asInt(0), 1);
    CHECK_EQ(out.array()[1].get("_id").asString(""), "star");
    CHECK_EQ(out.array()[1].get("count").asInt(0), 2);
}

TEST(agg_project_and_expressions) {
    Fixture f;
    Json m = Json::makeObject();
    m.set("width", 800.0);
    m.set("height", 600.0);
    f.access->itemMetaSet(f.ctx, "v", f.put("img.png", "p"), m, {});
    Json pipe = Json::parse(
        "[{\"$project\": {\"area\": {\"$multiply\": [\"$width\", \"$height\"]},"
        "\"label\": {\"$toUpper\": \"pic\"}}}]");
    Json out = f.access->itemAggregate(f.ctx, "v", pipe);
    CHECK_EQ(out.size(), static_cast<size_t>(1));
    CHECK_EQ(out.array()[0].get("area").asInt(0), 480000);
    CHECK_EQ(out.array()[0].get("label").asString(""), "PIC");
}

TEST(agg_limit_skip_sort) {
    Fixture f;
    for (int i = 0; i < 5; ++i)
        f.put("f" + std::to_string(i) + ".txt", "data" + std::to_string(i));
    Json pipe = Json::parse(
        "[{\"$sort\": {\"name\": 1}}, {\"$skip\": 1}, {\"$limit\": 2}]");
    Json out = f.access->itemAggregate(f.ctx, "v", pipe);
    CHECK_EQ(out.size(), static_cast<size_t>(2));
    CHECK_EQ(out.array()[0].get("name").asString(""), "f1.txt");
    CHECK_EQ(out.array()[1].get("name").asString(""), "f2.txt");
}

TEST(agg_min_max_push_addToSet) {
    Fixture f;
    std::string u1 = f.put("a.txt", "aaaa");
    std::string u2 = f.put("b.txt", "bb");
    f.tag(u1, {"x"});
    f.tag(u2, {"x"});
    Json pipe = Json::parse(
        "[{\"$group\": {\"_id\": null, \"min\": {\"$min\": \"$size\"},"
        "\"max\": {\"$max\": \"$size\"},"
        "\"all\": {\"$push\": \"$name\"},"
        "\"uniq\": {\"$addToSet\": \"$tags\"}}}]");
    Json out = f.access->itemAggregate(f.ctx, "v", pipe);
    CHECK_EQ(out.size(), static_cast<size_t>(1));
    Json g = out.array()[0];
    CHECK(g.get("_id").isNull());
    CHECK_EQ(g.get("min").asInt(0), 2);
    CHECK_EQ(g.get("max").asInt(0), 4);
    CHECK_EQ(g.get("all").size(), static_cast<size_t>(2));
    CHECK_EQ(g.get("uniq").size(), static_cast<size_t>(1));
}

TEST(agg_rejects_unknown_stage_and_accumulator) {
    Fixture f;
    bool threw = false;
    try {
        Json pipe = Json::parse("[{\"$bogus\": {}}]");
        f.access->itemAggregate(f.ctx, "v", pipe);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        Json pipe = Json::parse(
            "[{\"$group\": {\"_id\": null, \"n\": {\"$bogus\": 1}}}]");
        f.access->itemAggregate(f.ctx, "v", pipe);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        f.access->itemAggregate(f.ctx, "v", Json::makeObject());
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(agg_respects_read_permissions) {
    Fixture f;
    std::string uid = f.put("secret.txt", "s");
    Json patch = Json::makeObject();
    patch.set("mode", 384.0);
    f.access->itemMetaSet(f.ctx, "v", uid, patch, {});
    AuthContext other;
    other.username = "alice";
    other.userId = 7;
    Json pipe = Json::parse(
        "[{\"$group\": {\"_id\": \"$name\", \"n\": {\"$sum\": 1}}}]");
    bool denied = false;
    try {
        f.access->itemAggregate(other, "v", pipe);
    } catch (const Error& e) {
        denied = std::string(e.what()).find("read denied") !=
                 std::string::npos;
    }
    CHECK(denied);
}

}  // namespace

TEST(agg_arithmetic_and_string_expressions) {
    Fixture f;
    f.put("a.txt", "aaa");  // size 3
    Json pipeline = Json::parse(R"([
        {"$project": {
            "name": "$name",
            "diff": {"$subtract": [{"$literal": 10}, "$size"]},
            "prod": {"$multiply": [{"$literal": 2}, "$size"]},
            "quot": {"$divide": [{"$literal": 12}, {"$literal": 4}]},
            "low":  {"$toLower": "$name"},
            "up":   {"$toUpper": {"$literal": "abc"}},
            "cat":  {"$concat": [{"$literal": "x"}, "$name"]}
        }}
    ])");
    Json out = f.access->itemAggregate(f.ctx, "v", pipeline);
    CHECK_EQ(out.size(), size_t(1));
    Json row = out.array()[0];
    CHECK_EQ(row.get("name").asString(), std::string("a.txt"));
    CHECK_EQ(row.get("diff").asNumber(0), 7.0);
    CHECK_EQ(row.get("prod").asNumber(0), 6.0);
    CHECK_EQ(row.get("quot").asNumber(0), 3.0);
    CHECK_EQ(row.get("low").asString(), std::string("a.txt"));
    CHECK_EQ(row.get("up").asString(), std::string("ABC"));
    CHECK_EQ(row.get("cat").asString(), std::string("xa.txt"));

    // $divide by zero is rejected
    bool threw = false;
    Json bad = Json::parse(
        R"([{"$project": {"q": {"$divide": [{"$literal": 1}, {"$literal": 0}]}}}])");
    try {
        f.access->itemAggregate(f.ctx, "v", bad);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(agg_expression_operators) {
    Fixture f;
    f.put("a.txt", "aaa");  // size 3
    Json pipeline = Json::parse(R"([
        {"$project": {
            "abs":   {"$abs": {"$literal": -3.5}},
            "ceil":  {"$ceil": {"$literal": 3.2}},
            "floor": {"$floor": {"$literal": 3.8}},
            "trunc": {"$trunc": {"$literal": -3.8}},
            "sqrt":  {"$sqrt": {"$literal": 16}},
            "pow":   {"$pow": [{"$literal": 2}, "$size"]},
            "mod":   {"$mod": [{"$literal": 10}, {"$literal": 3}]},
            "exp":   {"$exp": {"$literal": 0}},
            "ln":    {"$ln": {"$literal": 1}},
            "log":   {"$log": [{"$literal": 8}, {"$literal": 2}]},
            "log10": {"$log10": {"$literal": 100}},
            "cmpN":  {"$cmp": [{"$literal": 1}, {"$literal": 2}]},
            "cmpS":  {"$cmp": [{"$literal": "b"}, {"$literal": "a"}]},
            "cmpE":  {"$cmp": ["$size", {"$literal": 3}]},
            "sub":   {"$substr": ["$name", {"$literal": 0}, {"$literal": 1}]}
        }}
    ])");
    Json out = f.access->itemAggregate(f.ctx, "v", pipeline);
    CHECK_EQ(out.size(), size_t(1));
    Json row = out.array()[0];
    CHECK_EQ(row.get("abs").asNumber(0), 3.5);
    CHECK_EQ(row.get("ceil").asNumber(0), 4.0);
    CHECK_EQ(row.get("floor").asNumber(0), 3.0);
    CHECK_EQ(row.get("trunc").asNumber(0), -3.0);
    CHECK_EQ(row.get("sqrt").asNumber(0), 4.0);
    CHECK_EQ(row.get("pow").asNumber(0), 8.0);
    CHECK_EQ(row.get("mod").asNumber(0), 1.0);
    CHECK_EQ(row.get("exp").asNumber(0), 1.0);
    CHECK_EQ(row.get("ln").asNumber(0), 0.0);
    CHECK_EQ(row.get("log").asNumber(0), 3.0);
    CHECK_EQ(row.get("log10").asNumber(0), 2.0);
    CHECK_EQ(row.get("cmpN").asNumber(0), -1.0);
    CHECK_EQ(row.get("cmpS").asNumber(0), 1.0);
    CHECK_EQ(row.get("cmpE").asNumber(0), 0.0);
    CHECK_EQ(row.get("sub").asString(), std::string("a"));
}

TEST(agg_sample_stage) {
    Fixture f;
    // distinct content per file: uids are content hashes, so identical
    // content would collapse into a single item
    for (int i = 0; i < 5; ++i)
        f.put("f" + std::to_string(i) + ".txt", "x" + std::to_string(i));
    Json some = f.access->itemAggregate(f.ctx, "v", Json::parse(R"([{"$sample": 3}])"));
    CHECK_EQ(some.size(), size_t(3));
    // a sample larger than the set keeps everything
    Json all = f.access->itemAggregate(f.ctx, "v", Json::parse(R"([{"$sample": 50}])"));
    CHECK_EQ(all.size(), size_t(5));
}

TEST(agg_fsck_reports_data_and_hash_errors) {
    Fixture f;
    std::string uid1 = f.put("one.txt", "one");
    f.put("two.txt", "two");
    // remove one content object behind the volume's back: the data pass
    // must report each missing object
    Json meta1 = f.access->itemMeta(f.ctx, "v", uid1);
    CHECK(f.storage->remove("v", meta1.get("hash").asString()));
    Json report = f.access->fsck(f.ctx, "v", {"data"});
    CHECK(report.contains("errors"));
    CHECK_EQ(report.get("errors").size(), size_t(1));
    CHECK_EQ(report.get("errors").array()[0].get("pass").asString(),
              std::string("data"));
    // corrupt the other object: the hash pass reports the mismatch
    Json meta2;
    Json listed = f.access->itemList(f.ctx, "v", "0");
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "two.txt") meta2 = it;
    std::string hash = meta2.get("hash").asString();
    std::string objectPath = f.root + "/store/v/data/" + hash.substr(0, 2) +
                             "/" + hash.substr(2, 2) + "/" + hash;
    {
        std::FILE* fp = std::fopen(objectPath.c_str(), "wb");
        CHECK(fp != nullptr);
        std::fputs("corrupted", fp);
        std::fclose(fp);
    }
    Json hashReport = f.access->fsck(f.ctx, "v", {"hash"});
    CHECK(hashReport.contains("errors"));
    CHECK_EQ(hashReport.get("errors").size(), size_t(1));
    CHECK_EQ(hashReport.get("errors").array()[0].get("pass").asString(),
              std::string("hash"));
    // both passes together accumulate two errors in one report
    Json both = f.access->fsck(f.ctx, "v", {"data", "hash"});
    CHECK_EQ(both.get("errors").size(), size_t(2));
}

int main() { return metatest::runAll("aggregate"); }
