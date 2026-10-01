#include "TestMain.hpp"
#include "accessapi/LocalAccessApi.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'v', 'e', 'r', 'X', 'X', 'X', 'X', 'X',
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

    std::string put(const std::string& name, const std::string& parent,
                    const std::string& data) {
        Json meta = access->itemPut(ctx, "v", parent, name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), "");
        return meta.get("uid").asString();
    }

    std::string contentOf(const std::string& uid) {
        std::string out;
        access->itemGetContent(ctx, "v", uid,
                               [&out](const uint8_t* p, int64_t n) {
                                   out.append(
                                       reinterpret_cast<const char*>(p),
                                       static_cast<size_t>(n));
                               });
        return out;
    }
};

}  // namespace

TEST(versions_chain_three_revisions) {
    Fixture f;
    std::string u1 = f.put("bracket.step", "0", "revision one");
    std::string u2 = f.put("bracket.step", "0", "revision two");
    std::string u3 = f.put("bracket.step", "0", "revision three");
    CHECK(u1 != u2);
    CHECK(u2 != u3);

    // head metadata: linked to its predecessor, version 3
    Json head = f.access->itemMeta(f.ctx, "v", u3);
    CHECK_EQ(head.get("prior").asString(), u2);
    CHECK_EQ(head.get("version").asInt(0), int64_t(3));

    // middle revision links both ways
    Json mid = f.access->itemMeta(f.ctx, "v", u2);
    CHECK_EQ(mid.get("prior").asString(), u1);
    CHECK_EQ(mid.get("next").asString(), u3);
    CHECK_EQ(mid.get("version").asInt(0), int64_t(2));

    // oldest revision points forward only
    Json old = f.access->itemMeta(f.ctx, "v", u1);
    CHECK_EQ(old.get("next").asString(), u2);
    CHECK(!old.contains("prior") ||
          old.get("prior").asString().empty());

    // versions from the head: newest first, three revisions
    Json revs = f.access->itemVersions(f.ctx, "v", u3);
    CHECK(revs.isArray());
    CHECK_EQ(revs.size(), size_t(3));
    CHECK_EQ(revs.array()[0].get("uid").asString(), u3);
    CHECK_EQ(revs.array()[0].get("version").asInt(0), int64_t(3));
    CHECK_EQ(revs.array()[1].get("uid").asString(), u2);
    CHECK_EQ(revs.array()[1].get("version").asInt(0), int64_t(2));
    CHECK_EQ(revs.array()[2].get("uid").asString(), u1);
    CHECK_EQ(revs.array()[2].get("version").asInt(0), int64_t(1));

    // versions from a middle revision reach the whole chain too
    Json revsFromMid = f.access->itemVersions(f.ctx, "v", u2);
    CHECK_EQ(revsFromMid.size(), size_t(3));
    CHECK_EQ(revsFromMid.array()[0].get("uid").asString(), u3);
    CHECK_EQ(revsFromMid.array()[2].get("uid").asString(), u1);

    // per-revision content stays addressable
    CHECK_EQ(f.contentOf(u1), std::string("revision one"));
    CHECK_EQ(f.contentOf(u2), std::string("revision two"));
    CHECK_EQ(f.contentOf(u3), std::string("revision three"));
}

TEST(versions_only_head_in_listing_and_trash) {
    Fixture f;
    std::string u1 = f.put("doc.txt", "0", "first");
    std::string u2 = f.put("doc.txt", "0", "second");
    (void)u2;

    // normal listing: only the head revision
    Json items = f.access->itemList(f.ctx, "v", "0");
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("uid").asString(), u2);
    CHECK_EQ(items.array()[0].get("name").asString(),
             std::string("doc.txt"));

    // trash: prior revisions are recoverable
    Json trash = f.access->itemTrash(f.ctx, "v");
    CHECK_EQ(trash.size(), size_t(1));
    CHECK_EQ(trash.array()[0].get("uid").asString(), u1);

    // versions still reports the full chain while in trash
    Json revs = f.access->itemVersions(f.ctx, "v", u2);
    CHECK_EQ(revs.size(), size_t(2));

    // find: only the head revision matches by name
    Json query = Json::parse(R"({"name":"doc.txt"})");
    Json hits = f.access->itemFind(f.ctx, "v", query, "", false, 0, 100);
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("uid").asString(), u2);
}

TEST(versions_identical_content_reput) {
    Fixture f;
    std::string u1 = f.put("same.txt", "0", "identical bytes");
    Json first = f.access->itemMeta(f.ctx, "v", u1);

    // re-put with identical content: same uid, same version, no new link
    std::string u2 = f.put("same.txt", "0", "identical bytes");
    CHECK_EQ(u1, u2);

    Json again = f.access->itemMeta(f.ctx, "v", u2);
    CHECK_EQ(again.get("version").asInt(0),
             first.get("version").asInt(0));
    CHECK(!again.contains("prior") ||
          again.get("prior").asString().empty());

    // a single revision, no chain
    Json revs = f.access->itemVersions(f.ctx, "v", u2);
    CHECK_EQ(revs.size(), size_t(1));
}

TEST(versions_overwrite_after_cycle_back) {
    Fixture f;
    // v1 -> v2 -> v3, then a write whose content matches v1: the new
    // head has v1's content as a NEW item (the uid is decoupled from
    // the content hash), is version 4 and links to v3.
    std::string u1 = f.put("cycle.txt", "0", "one");
    std::string u2 = f.put("cycle.txt", "0", "two");
    std::string u3 = f.put("cycle.txt", "0", "three");
    std::string u4 = f.put("cycle.txt", "0", "one");
    CHECK(u4 != u1);  // fresh identity; the content hash is shared
    CHECK_EQ(f.access->itemMeta(f.ctx, "v", u4).get("hash").asString(),
             f.access->itemMeta(f.ctx, "v", u1).get("hash").asString());

    Json head = f.access->itemMeta(f.ctx, "v", u4);
    CHECK_EQ(head.get("version").asInt(0), int64_t(4));
    CHECK_EQ(head.get("prior").asString(), u3);

    // the trashed v3 now points to the new head
    Json v3 = f.access->itemMeta(f.ctx, "v", u3);
    CHECK_EQ(v3.get("next").asString(), u4);

    // every write created its own item: the chain holds four
    // revisions, head first
    Json revs = f.access->itemVersions(f.ctx, "v", u4);
    CHECK_EQ(revs.size(), size_t(4));
    CHECK_EQ(revs.array()[0].get("uid").asString(), u4);
    CHECK_EQ(revs.array()[0].get("version").asInt(0), int64_t(4));
    CHECK_EQ(revs.array()[1].get("uid").asString(), u3);
    CHECK_EQ(revs.array()[2].get("uid").asString(), u2);
    CHECK_EQ(revs.array()[3].get("uid").asString(), u1);
}

TEST(versions_purge_drops_revision_from_chain) {
    Fixture f;
    std::string u1 = f.put("purged.txt", "0", "one");
    std::string u2 = f.put("purged.txt", "0", "two");
    std::string u3 = f.put("purged.txt", "0", "three");

    // purge the middle revision: the chain skips it
    CHECK(f.access->itemPurge(f.ctx, "v", u2));
    Json revs = f.access->itemVersions(f.ctx, "v", u3);
    CHECK_EQ(revs.size(), size_t(2));
    CHECK_EQ(revs.array()[0].get("uid").asString(), u3);
    CHECK_EQ(revs.array()[1].get("uid").asString(), u1);
}

TEST(versions_versions_command_and_api_surface) {
    // exercise the IAccessApi surface through LocalAccessApi (the same
    // wiring the CLI/FUSE/web use in-process)
    std::string root = mkTempDir();
    LocalAccessApi::Options opts;
    opts.root = root;
    opts.dbPath = root + "/api.db";
    LocalAccessApi api(opts);
    api.volumeCreate("v");
    Json firstJ = api.itemPutData("v", "doc.txt", "0", "first", 5);
    Json secondJ = api.itemPutData("v", "doc.txt", "0", "second", 6);
    std::string first = firstJ.get("uid").asString();
    std::string second = secondJ.get("uid").asString();
    CHECK(first != second);

    Json revs = api.itemVersions("v", second);
    CHECK(revs.isArray());
    CHECK_EQ(revs.size(), size_t(2));
    CHECK_EQ(revs.array()[0].get("uid").asString(), second);
    CHECK_EQ(revs.array()[1].get("uid").asString(), first);
    CHECK_EQ(revs.array()[0].get("version").asInt(0), int64_t(2));
    CHECK_EQ(revs.array()[1].get("version").asInt(0), int64_t(1));

    // prior revision content is still exportable through the API
    std::string dst = root + "/out.txt";
    CHECK(api.itemGet("v", first, dst));
    std::ifstream in(dst);
    std::string got((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    CHECK_EQ(got, std::string("first"));
}

int main() { return metatest::runAll("versions"); }
