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
                          's', '-', 'a', 'c', 'l', 'X', 'X', 'X', 'X', 'X',
                          'X', '\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

struct Fixture {
    std::string root;
    std::shared_ptr<db::SqliteDatabase> sqlite;
    std::shared_ptr<storage::LocalStorage> storage;
    std::shared_ptr<AccessService> access;
    AuthContext owner;
    AuthContext alice;
    AuthContext bob;
    AuthContext admin;

    Fixture()
        : root(mkTempDir()),
          sqlite(std::make_shared<db::SqliteDatabase>(root + "/t.db")),
          storage(std::make_shared<storage::LocalStorage>(root + "/store")) {
        access = std::make_shared<AccessService>(sqlite, sqlite, storage);
        access->setUserRepository(sqlite);
        owner.username = "owner";
        owner.userId = 1;
        alice.username = "alice";
        alice.userId = 2;
        bob.username = "bob";
        bob.userId = 3;
        admin.username = "admin";
        admin.userId = 4;
        admin.isAdmin = true;

        db::User u;
        u.id = 1;
        u.username = "owner";
        u.saltHex = "00";
        u.hashHex = "00";
        sqlite->createUser(u);
        db::User a;
        a.id = 2;
        a.username = "alice";
        a.saltHex = "00";
        a.hashHex = "00";
        sqlite->createUser(a);
        db::User b;
        b.id = 3;
        b.username = "bob";
        b.saltHex = "00";
        b.hashHex = "00";
        sqlite->createUser(b);
        db::User ad;
        ad.id = 4;
        ad.username = "admin";
        ad.saltHex = "00";
        ad.hashHex = "00";
        ad.admin = true;
        sqlite->createUser(ad);

        access->volumeCreate(owner, "v");
    }

    std::string put(const AuthContext& ctx, const std::string& name,
                    const std::string& data) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), "");
        return meta.get("uid").asString();
    }

    // put + restrict to owner-only (0600): the sharing-relevant case
    std::string putPrivate(const AuthContext& ctx, const std::string& name,
                           const std::string& data) {
        std::string uid = put(ctx, name, data);
        Json patch = Json::makeObject();
        patch.set("mode", 0600);
        access->itemMetaSet(ctx, "v", uid, patch, {});
        return uid;
    }

    bool canRead(const AuthContext& ctx, const std::string& uid) {
        try {
            access->itemMeta(ctx, "v", uid);
            return true;
        } catch (const Error&) {
            return false;
        }
    }

    bool canWrite(const AuthContext& ctx, const std::string& uid) {
        try {
            Json patch = Json::makeObject();
            patch.set("touched_by", ctx.username);
            access->itemMetaSet(ctx, "v", uid, patch, {});
            return true;
        } catch (const Error&) {
            return false;
        }
    }
};

}  // namespace

TEST(grant_denied_without_grant) {
    Fixture f;
    std::string uid = f.putPrivate(f.owner, "secret.txt", "top secret");
    // mode 0644: world bits deny read and write for non-owners
    CHECK(!f.canRead(f.alice, uid));
    CHECK(!f.canWrite(f.alice, uid));
}

TEST(grant_read_allows_read_not_write) {
    Fixture f;
    std::string uid = f.putPrivate(f.owner, "shared.txt", "hello");
    f.access->volumeGrantAdd(f.owner, "v", "alice", false);
    CHECK(f.canRead(f.alice, uid));
    CHECK(!f.canWrite(f.alice, uid));
    // content reads work too
    std::string got;
    f.access->itemGetContent(f.alice, "v", uid,
                             [&got](const uint8_t* p, int64_t n) {
                                 got.append(reinterpret_cast<const char*>(p),
                                            static_cast<size_t>(n));
                             });
    CHECK_EQ(got, std::string("hello"));
    // and writing is still denied
    CHECK(!f.canWrite(f.alice, uid));
}

TEST(grant_readwrite_allows_write) {
    Fixture f;
    std::string uid = f.putPrivate(f.owner, "shared.txt", "hello");
    f.access->volumeGrantAdd(f.owner, "v", "alice", true);
    CHECK(f.canRead(f.alice, uid));
    CHECK(f.canWrite(f.alice, uid));
    // the granted user can also create new items
    std::string nu = f.put(f.alice, "alice-file.txt", "from alice");
    CHECK(!nu.empty());
    // ...but cannot grant to others
    bool threw = false;
    try {
        f.access->volumeGrantAdd(f.alice, "v", "bob", false);
    } catch (const Error& e) {
        threw = e.code() == Errc::Permission;
    }
    CHECK(threw);
}

TEST(grant_revoke_removes_access) {
    Fixture f;
    std::string uid = f.putPrivate(f.owner, "shared.txt", "hello");
    f.access->volumeGrantAdd(f.owner, "v", "alice", false);
    CHECK(f.canRead(f.alice, uid));
    CHECK(f.access->volumeGrantRevoke(f.owner, "v", "alice"));
    CHECK(!f.canRead(f.alice, uid));
    // revoking again fails
    CHECK(!f.access->volumeGrantRevoke(f.owner, "v", "alice"));
}

TEST(grant_listing_and_upgrade) {
    Fixture f;
    f.putPrivate(f.owner, "shared.txt", "hello");
    f.access->volumeGrantAdd(f.owner, "v", "alice", false);
    f.access->volumeGrantAdd(f.owner, "v", "bob", true);
    Json grants = f.access->volumeGrants(f.owner, "v");
    CHECK_EQ(grants.size(), static_cast<size_t>(2));
    CHECK_EQ(grants.array()[0].get("user").asString(), std::string("alice"));
    CHECK(!grants.array()[0].get("read_write").asBool(false));
    CHECK_EQ(grants.array()[1].get("user").asString(), std::string("bob"));
    CHECK(grants.array()[1].get("read_write").asBool(false));
    // upgrade alice to read-write in place
    f.access->volumeGrantAdd(f.owner, "v", "alice", true);
    Json grants2 = f.access->volumeGrants(f.owner, "v");
    CHECK(grants2.array()[0].get("read_write").asBool(false));
}

TEST(grant_only_owner_or_admin_manages) {
    Fixture f;
    bool threw = false;
    try {
        f.access->volumeGrantAdd(f.alice, "v", "bob", false);
    } catch (const Error& e) {
        threw = e.code() == Errc::Permission;
    }
    CHECK(threw);
    // admin can grant
    Json g = f.access->volumeGrantAdd(f.admin, "v", "bob", false);
    CHECK_EQ(g.get("user").asString(), std::string("bob"));
    // non-owner cannot list grants either
    threw = false;
    try {
        f.access->volumeGrants(f.alice, "v");
    } catch (const Error& e) {
        threw = e.code() == Errc::Permission;
    }
    CHECK(threw);
}

TEST(grant_unknown_user_rejected) {
    Fixture f;
    bool threw = false;
    try {
        f.access->volumeGrantAdd(f.owner, "v", "nobody", false);
    } catch (const Error& e) {
        threw = e.code() == Errc::NotFound;
    }
    CHECK(threw);
    // granting to the owner is a no-op error
    threw = false;
    try {
        f.access->volumeGrantAdd(f.owner, "v", "owner", false);
    } catch (const Error& e) {
        threw = e.code() == Errc::Invalid;
    }
    CHECK(threw);
}

TEST(grant_scoped_per_volume) {
    Fixture f;
    f.access->volumeCreate(f.owner, "v2");
    std::string uid2;
    {
        Json meta = f.access->itemPut(
            f.owner, "v2", "0", "other.txt",
            reinterpret_cast<const uint8_t*>("v2 secret"),
            static_cast<int64_t>(9), "");
        uid2 = meta.get("uid").asString();
        Json patch = Json::makeObject();
        patch.set("mode", 0600);
        f.access->itemMetaSet(f.owner, "v2", uid2, patch, {});
    }
    f.access->volumeGrantAdd(f.owner, "v", "alice", false);
    bool ok = true;
    try {
        f.access->itemMeta(f.alice, "v2", uid2);
    } catch (const Error&) {
        ok = false;
    }
    CHECK(!ok);
    // the same grant on v2 opens it
    f.access->volumeGrantAdd(f.owner, "v2", "alice", false);
    ok = true;
    try {
        f.access->itemMeta(f.alice, "v2", uid2);
    } catch (const Error&) {
        ok = false;
    }
    CHECK(ok);
}

int main() { return metatest::runAll("volume sharing grants"); }
