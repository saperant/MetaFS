#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "core/entities/Errors.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                         's', '-', 'c', 'o', 'l', 'l', 'X', 'X', 'X', 'X',
                         'X', 'X', '\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

void writeFile(const std::string& path, const std::string& content) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f) {
        std::fwrite(content.data(), 1, content.size(), f);
        std::fclose(f);
    }
}

struct Fixture {
    std::string root;
    std::shared_ptr<LocalAccessApi> api;
    Fixture() : root(mkTempDir()) {
        LocalAccessApi::Options opts;
        opts.root = root;
        opts.dbPath = root + "/test.db";
        opts.authEnabled = false;
        api = std::make_shared<LocalAccessApi>(opts);
        api->volumeCreate("v");
    }
    std::string put(const std::string& name, const std::string& content) {
        std::string path = root + "/" + name;
        writeFile(path, content);
        Json meta = api->itemPut("v", name, "0", path);
        return meta.get("uid").asString();
    }
    std::vector<std::string> listOf(const std::string& uid) {
        std::vector<std::string> out;
        Json list = api->itemMeta("v", uid).get("list");
        if (list.isArray())
            for (const auto& e : list.array())
                out.push_back(e.asString());
        return out;
    }
};

}  // namespace

TEST(collection_order_dedup_and_removal) {
    Fixture f;
    std::string a = f.put("a.mp3", "alpha");
    std::string b = f.put("b.mp3", "bravo");
    std::string c = f.put("c.mp3", "charlie");
    std::string d = f.put("d.mp3", "delta");
    Json playlist = f.api->itemMkdir("v", "playlist", "0");
    std::string pl = playlist.get("uid").asString();

    // appending preserves the call order
    f.api->itemCollect("v", pl, {a, b, c});
    std::vector<std::string> list = f.listOf(pl);
    CHECK_EQ(list.size(), size_t(3));
    CHECK_EQ(list[0], a);
    CHECK_EQ(list[1], b);
    CHECK_EQ(list[2], c);

    // a repeated member keeps its position; new ones append
    f.api->itemCollect("v", pl, {b, d});
    list = f.listOf(pl);
    CHECK_EQ(list.size(), size_t(4));
    CHECK_EQ(list[1], b);
    CHECK_EQ(list[3], d);

    // the collection listing returns the members in order
    Json items = f.api->itemCollection("v", pl);
    CHECK_EQ(items.size(), size_t(4));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("a.mp3"));
    CHECK_EQ(items.array()[1].get("name").asString(), std::string("b.mp3"));
    CHECK_EQ(items.array()[2].get("name").asString(), std::string("c.mp3"));
    CHECK_EQ(items.array()[3].get("name").asString(), std::string("d.mp3"));

    // removal keeps the order of the rest
    f.api->itemUncollect("v", pl, {b});
    list = f.listOf(pl);
    CHECK_EQ(list.size(), size_t(3));
    CHECK_EQ(list[0], a);
    CHECK_EQ(list[1], c);
    CHECK_EQ(list[2], d);

    // removing a non-member fails
    bool threw = false;
    try {
        f.api->itemUncollect("v", pl, {b});
    } catch (const Error& e) {
        threw = e.code() == Errc::NoEntry;
    }
    CHECK(threw);

    // the last removal drops the key entirely
    f.api->itemUncollect("v", pl, {a, c, d});
    CHECK(f.api->itemMeta("v", pl).get("list").isNull());
    CHECK_EQ(f.api->itemCollection("v", pl).size(), size_t(0));
}

TEST(collection_member_visibility) {
    Fixture f;
    std::string a = f.put("a.mp3", "alpha");
    std::string b = f.put("b.mp3", "bravo");
    Json playlist = f.api->itemMkdir("v", "playlist", "0");
    std::string pl = playlist.get("uid").asString();
    f.api->itemCollect("v", pl, {a, b});

    // a trashed member is skipped, and returns in place after undelete
    f.api->itemRm("v", a);
    Json items = f.api->itemCollection("v", pl);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("b.mp3"));
    f.api->itemUndelete("v", a);
    items = f.api->itemCollection("v", pl);
    CHECK_EQ(items.size(), size_t(2));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("a.mp3"));

    // a purged member is skipped (dangling entry tolerated)
    f.api->itemRm("v", a);
    f.api->itemPurge("v", a);
    items = f.api->itemCollection("v", pl);
    CHECK_EQ(items.size(), size_t(1));
}

TEST(collection_validation) {
    Fixture f;
    std::string a = f.put("a.mp3", "alpha");
    Json playlist = f.api->itemMkdir("v", "playlist", "0");
    std::string pl = playlist.get("uid").asString();

    // an item cannot be collected into itself
    bool self = false;
    try {
        f.api->itemCollect("v", pl, {pl});
    } catch (const Error& e) {
        self = e.code() == Errc::Invalid;
    }
    CHECK(self);

    // targets must exist
    bool missing = false;
    try {
        // well-formed (sha256-shaped) but nonexistent
        f.api->itemCollect("v", pl,
                           {"eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"
                            "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"});
    } catch (const Error& e) {
        missing = e.code() == Errc::NoEntry;
    }
    CHECK(missing);

    // an empty batch is invalid
    bool empty = false;
    try {
        f.api->itemCollect("v", pl, {});
    } catch (const Error& e) {
        empty = e.code() == Errc::Invalid;
    }
    CHECK(empty);

    // a successful collect bumps the collection's version
    int64_t before = f.api->itemMeta("v", pl).get("version").asInt(0);
    f.api->itemCollect("v", pl, {a});
    CHECK(f.api->itemMeta("v", pl).get("version").asInt(0) > before);
}

TEST(collection_queryable) {
    Fixture f;
    std::string a = f.put("a.mp3", "alpha");
    std::string b = f.put("b.mp3", "bravo");
    Json playlist = f.api->itemMkdir("v", "playlist", "0");
    std::string pl = playlist.get("uid").asString();
    f.api->itemCollect("v", pl, {a, b});

    // collections are findable by the list key
    Json q = Json::makeObject();
    Json cond = Json::makeObject();
    cond.set("$exists", true);
    q.set("list", cond);
    Json hits = f.api->itemFind("v", q, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("uid").asString(), pl);

    // and by membership (array containment)
    Json q2 = Json::makeObject();
    q2.set("list", a);
    hits = f.api->itemFind("v", q2, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(),
             std::string("playlist"));
}

int main() { return metatest::runAll("collections"); }
