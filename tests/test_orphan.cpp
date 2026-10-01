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
                          's', '-', 'o', 'r', 'p', 'h', 'X', 'X', 'X', 'X',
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
                                    static_cast<int64_t>(data.size()), "");
        return meta.get("uid").asString();
    }

    // fsck report helpers
    int64_t errorCount(const Json& report) {
        return report.get("error_count").asInt(0);
    }
    std::vector<std::string> errorsWithPass(const Json& report,
                                            const std::string& pass) {
        std::vector<std::string> out;
        Json errs = report.get("errors");
        if (!errs.isArray()) return out;
        for (const auto& e : errs.array())
            if (e.get("pass").asString("") == pass)
                out.push_back(e.get("uid").asString(""));
        return out;
    }
};

}  // namespace

TEST(fsck_orphan_clean_volume) {
    Fixture f;
    f.put("a.txt", "hello");
    f.put("b.txt", "world");
    Json report = f.access->fsck(f.ctx, "v", {"orphan"});
    CHECK_EQ(f.errorCount(report), int64_t(0));
}

TEST(fsck_orphan_detects_unreferenced_object) {
    Fixture f;
    std::string uid = f.put("a.txt", "hello");
    // simulate an orphaned object: content stored without metadata
    std::string data = "orphaned-bytes";
    std::string orphanHash =
        f.storage->put("v", reinterpret_cast<const uint8_t*>(data.data()),
                       static_cast<int64_t>(data.size()));
    CHECK(orphanHash != uid);
    Json report = f.access->fsck(f.ctx, "v", {"orphan"});
    CHECK_EQ(f.errorCount(report), int64_t(1));
    auto orphans = f.errorsWithPass(report, "orphan");
    CHECK_EQ(orphans.size(), static_cast<size_t>(1));
    CHECK_EQ(orphans[0], orphanHash);
}

TEST(fsck_orphan_trashed_items_still_referenced) {
    Fixture f;
    std::string uid = f.put("a.txt", "hello");
    f.access->itemRm(f.ctx, "v", uid);
    // rm moves to trash; the content object stays referenced (addressable
    // until purge), so the orphan pass must not flag it
    Json report = f.access->fsck(f.ctx, "v", {"orphan"});
    CHECK_EQ(f.errorCount(report), int64_t(0));
    // purge removes the content object together with the metadata: the
    // volume must be clean afterwards, not orphaned
    f.access->itemPurge(f.ctx, "v", uid);
    Json report2 = f.access->fsck(f.ctx, "v", {"orphan"});
    CHECK_EQ(f.errorCount(report2), int64_t(0));
}

TEST(fsck_orphan_in_default_pass) {
    Fixture f;
    std::string data = "stray";
    f.storage->put("v", reinterpret_cast<const uint8_t*>(data.data()),
                   static_cast<int64_t>(data.size()));
    Json report = f.access->fsck(f.ctx, "v", {});
    CHECK(f.errorCount(report) >= 1);
    CHECK(f.errorsWithPass(report, "orphan").size() == static_cast<size_t>(1));
}

TEST(fsck_orphan_thumbnail_not_flagged) {
    Fixture f;
    std::string uid = f.put("a.txt", "hello");
    // an object referenced only via thumb.hash must not be an orphan
    std::string png = "fakepng";
    std::string thumbHash =
        f.storage->put("v", reinterpret_cast<const uint8_t*>(png.data()),
                       static_cast<int64_t>(png.size()));
    Json patch = Json::makeObject();
    patch.setPath("thumb.hash", Json(thumbHash));
    f.access->itemMetaSet(f.ctx, "v", uid, patch, {});
    Json report = f.access->fsck(f.ctx, "v", {"orphan"});
    CHECK_EQ(f.errorCount(report), int64_t(0));
}

TEST(storage_list_roundtrip) {
    Fixture f;
    std::string u1 = f.put("a.txt", "one");
    std::string u2 = f.put("b.txt", "two");
    auto objects = f.storage->list("v");
    CHECK_EQ(objects.size(), static_cast<size_t>(2));
    // storage is content-addressed: the objects are the items' content
    // hashes, which are decoupled from the item uids
    std::string h1 = f.access->itemMeta(f.ctx, "v", u1)
                         .get("hash")
                         .asString();
    std::string h2 = f.access->itemMeta(f.ctx, "v", u2)
                         .get("hash")
                         .asString();
    bool saw1 = false, saw2 = false;
    for (const auto& h : objects) {
        if (h == h1) saw1 = true;
        if (h == h2) saw2 = true;
    }
    CHECK(saw1);
    CHECK(saw2);
    // an empty (nonexistent) volume lists nothing, no throw
    auto none = f.storage->list("nosuchvol");
    CHECK_EQ(none.size(), static_cast<size_t>(0));
}

int main() { return metatest::runAll("fsck orphan sweep"); }
