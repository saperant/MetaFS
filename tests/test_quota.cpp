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
                          's', '-', 'q', 'u', 'o', 't', 'a', 'X', 'X', 'X',
                          'X', 'X', 'X', '\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    AuthContext admin;
    AuthContext alice;

    Fixture()
        : root(mkTempDir()),
          sqlite(std::make_shared<db::SqliteDatabase>(root + "/t.db")),
          storage(std::make_shared<storage::LocalStorage>(root + "/store")) {
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        access->setUserRepository(sqlite);
        admin.username = "admin";
        admin.isAdmin = true;
        alice.username = "alice";
        alice.isAdmin = false;
        access->volumeCreate(admin, "v");

        db::User u;
        u.username = "alice";
        u.saltHex = "00";
        u.hashHex = "00";
        sqlite->createUser(u);
        db::User a;
        a.username = "admin";
        a.saltHex = "00";
        a.hashHex = "00";
        a.admin = true;
        sqlite->createUser(a);
    }

    std::string put(const AuthContext& ctx, const std::string& name,
                    const std::string& data) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), "");
        return meta.get("uid").asString();
    }
};

}  // namespace

TEST(quota_unlimited_by_default) {
    Fixture f;
    Json q = f.access->userQuota(f.alice, "alice");
    CHECK_EQ(q.get("user").asString(), std::string("alice"));
    CHECK_EQ(q.get("quota").asInt(-2), int64_t(-1));
    CHECK_EQ(q.get("usage").asInt(-1), int64_t(0));
    CHECK_EQ(q.get("available").asInt(-2), int64_t(-1));
    CHECK_EQ(q.get("items").asInt(-1), int64_t(0));
}

TEST(quota_usage_tracks_puts) {
    Fixture f;
    f.put(f.alice, "a.txt", std::string(1000, 'a'));
    f.put(f.alice, "b.txt", std::string(500, 'b'));
    // another user's data does not count for alice
    AuthContext bob;
    bob.username = "bob";
    f.put(bob, "c.txt", std::string(9999, 'c'));
    Json q = f.access->userQuota(f.alice, "alice");
    CHECK_EQ(q.get("usage").asInt(-1), int64_t(1500));
    CHECK_EQ(q.get("items").asInt(-1), int64_t(2));
}

TEST(quota_set_and_enforce) {
    Fixture f;
    f.put(f.alice, "a.txt", std::string(1000, 'a'));
    Json q = f.access->userQuotaSet(f.admin, "alice", 1500);
    CHECK_EQ(q.get("quota").asInt(-1), int64_t(1500));
    CHECK_EQ(q.get("available").asInt(-1), int64_t(500));

    // fits exactly
    f.put(f.alice, "b.txt", std::string(500, 'b'));
    // exceeds
    bool threw = false;
    try {
        f.put(f.alice, "c.txt", std::string(1, 'c'));
    } catch (const Error& e) {
        threw = e.code() == Errc::TooLarge;
    }
    CHECK(threw);

    // usage unchanged after the rejected write
    Json q2 = f.access->userQuota(f.alice, "alice");
    CHECK_EQ(q2.get("usage").asInt(-1), int64_t(1500));
    CHECK_EQ(q2.get("available").asInt(-1), int64_t(0));
}

TEST(quota_dedup_refresh_does_not_double_count) {
    Fixture f;
    f.access->userQuotaSet(f.admin, "alice", 1000);
    std::string data(600, 'x');
    f.put(f.alice, "a.txt", data);
    // identical re-put refreshes in place: usage must stay at 600
    f.put(f.alice, "a.txt", data);
    Json q = f.access->userQuota(f.alice, "alice");
    CHECK_EQ(q.get("usage").asInt(-1), int64_t(600));
    CHECK_EQ(q.get("items").asInt(-1), int64_t(1));
}

TEST(quota_rm_frees_usage_purge_beyond_limit) {
    Fixture f;
    f.access->userQuotaSet(f.admin, "alice", 1000);
    std::string uid = f.put(f.alice, "a.txt", std::string(1000, 'a'));
    bool threw = false;
    try {
        f.put(f.alice, "b.txt", std::string(1, 'b'));
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
    // rm moves to trash; live usage drops
    f.access->itemRm(f.alice, "v", uid);
    Json q = f.access->userQuota(f.alice, "alice");
    CHECK_EQ(q.get("usage").asInt(-1), int64_t(0));
    // space is usable again
    f.put(f.alice, "b.txt", std::string(1000, 'b'));
}

TEST(quota_permissions) {
    Fixture f;
    // non-admin cannot query someone else
    bool threw = false;
    try {
        f.access->userQuota(f.alice, "admin");
    } catch (const Error& e) {
        threw = e.code() == Errc::Permission;
    }
    CHECK(threw);
    // non-admin cannot set any quota
    threw = false;
    try {
        f.access->userQuotaSet(f.alice, "alice", 100);
    } catch (const Error& e) {
        threw = e.code() == Errc::Permission;
    }
    CHECK(threw);
    // querying self works without a username argument
    Json q = f.access->userQuota(f.alice, "");
    CHECK_EQ(q.get("user").asString(), std::string("alice"));
}

TEST(quota_set_unlimited_again) {
    Fixture f;
    f.put(f.alice, "a.txt", std::string(1000, 'a'));
    f.access->userQuotaSet(f.admin, "alice", 100);
    bool threw = false;
    try {
        f.put(f.alice, "b.txt", std::string(1000, 'b'));
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
    f.access->userQuotaSet(f.admin, "alice", -1);
    f.put(f.alice, "b.txt", std::string(1000, 'b'));
    Json q = f.access->userQuota(f.alice, "alice");
    CHECK_EQ(q.get("quota").asInt(-2), int64_t(-1));
    CHECK_EQ(q.get("usage").asInt(-1), int64_t(2000));
}

TEST(quota_no_user_repository_means_unlimited) {
    // no setUserRepository attached: writes never fail on quota
    auto root = mkTempDir();
    auto sqlite = std::make_shared<db::SqliteDatabase>(root + "/t.db");
    auto storage = std::make_shared<storage::LocalStorage>(root + "/store");
    auto access = std::make_shared<AccessService>(sqlite, sqlite, storage);
    AuthContext alice;
    alice.username = "alice";
    access->volumeCreate(alice, "v");
    std::string data(100000, 'x');
    Json meta = access->itemPut(alice, "v", "0", "a.txt",
                                reinterpret_cast<const uint8_t*>(data.data()),
                                static_cast<int64_t>(data.size()), "");
    CHECK(!meta.get("uid").asString().empty());
}

TEST(quota_persists_in_sqlite) {
    Fixture f;
    f.access->userQuotaSet(f.admin, "alice", 12345);
    auto byName = f.sqlite->findByName("alice");
    CHECK(byName.has_value());
    CHECK_EQ(byName->quota, int64_t(12345));
    auto byId = f.sqlite->findById(byName->id);
    CHECK(byId.has_value());
    CHECK_EQ(byId->quota, int64_t(12345));
    auto all = f.sqlite->allUsers();
    for (const auto& u : all)
        if (u.username == "alice") CHECK_EQ(u.quota, int64_t(12345));
}
int main() { return metatest::runAll("quota"); }
