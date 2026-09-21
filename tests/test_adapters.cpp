#include "TestMain.hpp"

#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "adapters/sqlauth/SqlAuthenticator.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/entities/Item.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/AuthService.hpp"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace metafs;

namespace {

std::string tmpPath(const char* tag) {
    std::string tmpl = std::string("/tmp/metafs-test-XXXXXX");
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir) + "/" + tag;
}

[[maybe_unused]] AuthContext adminCtx() {
    AuthContext ctx;
    ctx.username = "admin";
    ctx.isAdmin = true;
    return ctx;
}

} // namespace

TEST(crypto_sha256_known_vector) {
    crypto::OpenSslCrypto c;
    // sha256("hello world") known vector
    std::string data = "hello world";
    CHECK_EQ(c.sha256Hex(reinterpret_cast<const uint8_t*>(data.data()),
                         data.size()),
             std::string("b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee90"
                         "88f7ace2efcde9"));
}

TEST(crypto_pbkdf2_deterministic) {
    crypto::OpenSslCrypto c;
    std::string salt = "0011223344556677";
    auto k1 = c.pbkdf2("password", salt, 1000, 32);
    auto k2 = c.pbkdf2("password", salt, 1000, 32);
    auto k3 = c.pbkdf2("Password", salt, 1000, 32);
    CHECK(k1 == k2);
    CHECK(k1 != k3);
    CHECK_EQ(k1.size(), size_t(32));
}

TEST(crypto_base64_roundtrip) {
    crypto::OpenSslCrypto c;
    std::string data = "binary\x00\x01\x02" "data";
    std::string enc = c.base64Encode(data);
    std::string dec;
    CHECK(c.base64Decode(enc, dec));
    CHECK_EQ(dec, data);
}

TEST(crypto_constant_time) {
    crypto::OpenSslCrypto c;
    CHECK(c.constantTimeEquals("abc", "abc"));
    CHECK(!c.constantTimeEquals("abc", "abd"));
    CHECK(!c.constantTimeEquals("abc", "abcd"));
}

TEST(storage_put_dedup_and_read) {
    std::string root = tmpPath("store");
    storage::LocalStorage st(root);
    std::string data = "some content";
    std::string h1 = st.put("alpha",
                            reinterpret_cast<const uint8_t*>(data.data()),
                            static_cast<int64_t>(data.size()));
    // same content -> same hash, no second write
    std::string h2 = st.put("alpha",
                            reinterpret_cast<const uint8_t*>(data.data()),
                            static_cast<int64_t>(data.size()));
    CHECK_EQ(h1, h2);
    CHECK_EQ(h1.size(), size_t(64));
    auto back = st.readAll("alpha", h1);
    std::string content(back.begin(), back.end());
    CHECK_EQ(content, data);
    CHECK(st.exists("alpha", h1));
    CHECK(st.remove("alpha", h1));
    CHECK(!st.exists("alpha", h1));
}

TEST(storage_rejects_invalid_hash) {
    std::string root = tmpPath("store2");
    storage::LocalStorage st(root);
    CHECK(st.open("alpha", "not-a-hash") == nullptr);
    CHECK(st.open("alpha", "ZZ91c8ad36ec29748eb84b72b7a6c4db9d93041ed8f1344bc"
                            "2453c692b") == nullptr);
}

TEST(sqlite_volume_crud) {
    std::string db = tmpPath("vol.db");
    db::SqliteDatabase sqlite(db);
    db::ItemRepository& items = sqlite;
    CHECK(!items.volumeExists("alpha"));
    items.createVolume("alpha", "a" + std::string(62, '0'), 1000, 1);
    CHECK(items.volumeExists("alpha"));
    CHECK_EQ(items.volumes().size(), size_t(1));
    CHECK_EQ(items.volumes()[0], std::string("alpha"));
    CHECK_EQ(items.volumeCtime("alpha"), int64_t(1000));
    CHECK(items.dropVolume("alpha"));
    CHECK(!items.volumeExists("alpha"));
}

TEST(sqlite_item_crud) {
    std::string db = tmpPath("items.db");
    db::SqliteDatabase sqlite(db);
    db::ItemRepository& items = sqlite;
    items.createVolume("alpha", std::string(64, 'a'), 1000, 1);
    Json meta = Json::makeObject();
    std::string uid(64, 'b');
    meta.set("uid", uid);
    meta.set("name", "test.txt");
    meta.set("size", 5);
    Item item(meta);
    item.setUid(uid);
    items.upsertItem("alpha", item);
    auto back = items.getItem("alpha", uid);
    CHECK(back.has_value());
    CHECK_EQ(back->name(), std::string("test.txt"));
    CHECK_EQ(back->size(), int64_t(5));
    CHECK_EQ(items.countItems("alpha"), int64_t(1));
    // update
    meta.set("size", 10);
    Item updated(meta);
    updated.setUid(uid);
    items.upsertItem("alpha", updated);
    CHECK_EQ(items.getItem("alpha", uid)->size(), int64_t(10));
    // delete flag
    Json m2 = items.getItem("alpha", uid)->meta();
    m2.set("deleted", true);
    Item del(m2);
    del.setUid(uid);
    items.upsertItem("alpha", del);
    CHECK_EQ(items.countItems("alpha"), int64_t(0));
    CHECK_EQ(items.allItems("alpha", true).size(), size_t(1));
    items.removeItem("alpha", uid);
    CHECK(!items.getItem("alpha", uid).has_value());
}

TEST(sqlite_fts) {
    std::string db = tmpPath("fts.db");
    db::SqliteDatabase sqlite(db);
    db::FtsRepository& fts = sqlite;
    fts.index("alpha", std::string(64, 'c'), {"hello", "world"});
    fts.index("alpha", std::string(64, 'd'), {"hello"});
    auto hits = fts.find("alpha", "hello");
    CHECK_EQ(hits.size(), size_t(2));
    auto hitsWorld = fts.find("alpha", "world");
    CHECK_EQ(hitsWorld.size(), size_t(1));
    fts.remove("alpha", std::string(64, 'c'));
    CHECK_EQ(fts.find("alpha", "world").size(), size_t(0));
}

TEST(auth_register_login) {
    std::string db = tmpPath("auth.db");
    auto sqlite = std::make_shared<db::SqliteDatabase>(db);
    auto crypto = std::make_shared<crypto::OpenSslCrypto>();
    auto authenticator =
        std::make_shared<auth::SqlAuthenticator>(sqlite, crypto);
    AuthService auth(authenticator, sqlite, crypto);

    Json reg = auth.registerUser("alice", "password123");
    CHECK_EQ(reg.get("username").asString(), std::string("alice"));

    Json login = auth.login("alice", "password123");
    CHECK(login.get("token").isString());
    std::string token = login.get("token").asString();
    CHECK(!token.empty());

    Json verify = auth.verify(token);
    CHECK_EQ(verify.get("username").asString(), std::string("alice"));

    AuthContext ctx = auth.contextFor(token);
    CHECK_EQ(ctx.username, std::string("alice"));

    bool failed = false;
    try {
        (void)auth.login("alice", "wrongpassword");
    } catch (const Error&) {
        failed = true;
    }
    CHECK(failed);

    CHECK(auth.logout(token));
    bool failedAfterLogout = false;
    try {
        (void)auth.verify(token);
    } catch (const Error&) {
        failedAfterLogout = true;
    }
    CHECK(failedAfterLogout);
}

TEST(auth_password_never_stored_plaintext) {
    std::string db = tmpPath("pw.db");
    auto sqlite = std::make_shared<db::SqliteDatabase>(db);
    auto crypto = std::make_shared<crypto::OpenSslCrypto>();
    auto authenticator =
        std::make_shared<auth::SqlAuthenticator>(sqlite, crypto);
    AuthService auth(authenticator, sqlite, crypto);
    auth.registerUser("bob", "secretsecret");
    auto user = sqlite->findByName("bob");
    CHECK(user.has_value());
    CHECK(user->hashHex != "secretsecret");
    CHECK(user->hashHex.size() == 64);  // 32 bytes hex
    CHECK(user->saltHex.size() > 0);
}

int main() { return metatest::runAll("adapters & crypto"); }
