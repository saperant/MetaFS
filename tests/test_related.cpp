#include "TestMain.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/entities/Errors.hpp"
#include "core/usecases/AccessService.hpp"
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'r', 'e', 'l', 'X', 'X', 'X', 'X', 'X',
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

    std::vector<std::string> relatedOf(const std::string& uid) {
        std::vector<std::string> out;
        Json rel = access->itemMeta(ctx, "v", uid).get("related");
        if (rel.isArray())
            for (const auto& e : rel.array()) out.push_back(e.asString());
        return out;
    }
};

}  // namespace

TEST(related_relate_is_symmetric) {
    Fixture f;
    std::string a = f.put("chapter.pdf", "one");
    std::string b = f.put("book.pdf", "two");

    Json meta = f.access->itemRelate(f.ctx, "v", a, {b});
    CHECK_EQ(meta.get("related").array().size(), size_t(1));
    CHECK_EQ(meta.get("related").array()[0].asString(), b);

    // the link is symmetric: b also points back at a
    CHECK_EQ(f.relatedOf(b), std::vector<std::string>({a}));
    // and relating the same pair again is a no-op
    f.access->itemRelate(f.ctx, "v", b, {a});
    CHECK_EQ(f.relatedOf(a), std::vector<std::string>({b}));
    CHECK_EQ(f.relatedOf(b), std::vector<std::string>({a}));
}

TEST(related_relate_multiple_targets) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    std::string b = f.put("b.txt", "b");
    std::string c = f.put("c.txt", "c");

    f.access->itemRelate(f.ctx, "v", a, {b, c});
    CHECK_EQ(f.relatedOf(a), std::vector<std::string>({b, c}));
    CHECK_EQ(f.relatedOf(b), std::vector<std::string>({a}));
    CHECK_EQ(f.relatedOf(c), std::vector<std::string>({a}));

    // repeated target in one call links once
    f.access->itemRelate(f.ctx, "v", a, {b, b});
    CHECK_EQ(f.relatedOf(a), std::vector<std::string>({b, c}));
}

TEST(related_relate_errors) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    std::string b = f.put("b.txt", "b");

    bool self = false;
    try {
        f.access->itemRelate(f.ctx, "v", a, {a});
    } catch (const Error& e) {
        self = e.code() == Errc::Invalid;
    }
    CHECK(self);
    // no self-link was written
    CHECK(f.relatedOf(a).empty());

    bool missing = false;
    try {
        // well-formed uid that does not exist
        f.access->itemRelate(f.ctx, "v", a, {std::string(64, '0')});
    } catch (const Error& e) {
        missing = e.code() == Errc::NoEntry;
    }
    CHECK(missing);

    bool empty = false;
    try {
        f.access->itemRelate(f.ctx, "v", a, {});
    } catch (const Error& e) {
        empty = e.code() == Errc::Invalid;
    }
    CHECK(empty);

    bool badUid = false;
    try {
        f.access->itemRelate(f.ctx, "v", a, {b, "not a uid!"});
    } catch (const Error& e) {
        badUid = e.code() == Errc::Invalid;
    }
    CHECK(badUid);
    // the batch failed before any write: b is untouched
    CHECK(f.relatedOf(b).empty());
}

TEST(related_unrelate_removes_both_sides) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    std::string b = f.put("b.txt", "b");
    std::string c = f.put("c.txt", "c");
    f.access->itemRelate(f.ctx, "v", a, {b, c});

    f.access->itemUnrelate(f.ctx, "v", a, {b});
    CHECK_EQ(f.relatedOf(a), std::vector<std::string>({c}));
    CHECK(f.relatedOf(b).empty());

    // removing the last link removes the key entirely
    f.access->itemUnrelate(f.ctx, "v", a, {c});
    CHECK(f.access->itemMeta(f.ctx, "v", a).get("related").isNull());

    bool notRelated = false;
    try {
        f.access->itemUnrelate(f.ctx, "v", a, {b});
    } catch (const Error& e) {
        notRelated = e.code() == Errc::NoEntry;
    }
    CHECK(notRelated);
}

TEST(related_related_lists_metadata) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    std::string b = f.put("book.pdf", "b");
    f.access->itemRelate(f.ctx, "v", a, {b});

    Json items = f.access->itemRelated(f.ctx, "v", a);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("uid").asString(), b);
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("book.pdf"));
}

TEST(related_purge_drops_links_on_survivors) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    std::string b = f.put("b.txt", "b");
    std::string c = f.put("c.txt", "c");
    f.access->itemRelate(f.ctx, "v", a, {b, c});
    f.access->itemRelate(f.ctx, "v", b, {c});

    f.access->itemRm(f.ctx, "v", c);
    f.access->itemPurge(f.ctx, "v", c);

    // only the links to c are gone; a and b remain related to each other
    CHECK_EQ(f.relatedOf(a), std::vector<std::string>({b}));
    CHECK_EQ(f.relatedOf(b), std::vector<std::string>({a}));
}

TEST(related_relations_not_transitive_and_searchable) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    std::string b = f.put("b.txt", "b");
    std::string c = f.put("c.txt", "c");
    f.access->itemRelate(f.ctx, "v", a, {b});
    f.access->itemRelate(f.ctx, "v", b, {c});

    // a-b and b-c related, but a-c is not (Zotero semantics)
    CHECK_EQ(f.relatedOf(a), std::vector<std::string>({b}));
    CHECK_EQ(f.relatedOf(c), std::vector<std::string>({b}));

    // "related" is an ordinary metadata key: MQL finds it
    Json query = Json::parse(R"({"related": ")" + b + R"("})");
    Json hits = f.access->itemFind(f.ctx, "v", query, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(2));
}

TEST(meta_version_bumps_on_every_meta_write) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    CHECK_EQ(f.access->itemMeta(f.ctx, "v", a).get("version").asInt(0),
             int64_t(1));

    Json patch = Json::makeObject();
    patch.set("rating", 5.0);
    Json updated = f.access->itemMetaSet(f.ctx, "v", a, patch, {});
    CHECK_EQ(updated.get("version").asInt(0), int64_t(2));

    updated = f.access->itemMetaSet(f.ctx, "v", a, Json::makeObject(),
                                   {"rating"});
    CHECK_EQ(updated.get("version").asInt(0), int64_t(3));
    CHECK(updated.get("rating").isNull());
}

TEST(meta_expect_version_guards_concurrent_writes) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    Json patch = Json::makeObject();
    patch.set("rating", 5.0);

    // correct expectation passes
    Json ok = f.access->itemMetaSet(f.ctx, "v", a, patch, {}, 1);
    CHECK_EQ(ok.get("version").asInt(0), int64_t(2));

    // a stale expectation (client saw version 1) conflicts
    Json stale = Json::makeObject();
    stale.set("note", "written by stale client");
    bool conflicted = false;
    try {
        f.access->itemMetaSet(f.ctx, "v", a, stale, {}, 1);
    } catch (const Error& e) {
        conflicted = e.code() == Errc::Conflict;
    }
    CHECK(conflicted);

    // the conflicting write was rejected: no note, version unchanged
    Json meta = f.access->itemMeta(f.ctx, "v", a);
    CHECK(meta.get("note").isNull());
    CHECK_EQ(meta.get("version").asInt(0), int64_t(2));
    CHECK_EQ(meta.get("rating").asInt(0), int64_t(5));

    // expectVersion 0 skips the check (legacy behavior)
    Json legacy = f.access->itemMetaSet(f.ctx, "v", a, stale, {}, 0);
    CHECK_EQ(legacy.get("note").asString(), std::string("written by stale client"));
}

TEST(meta_expect_version_zero_or_negative_rejected_checked_only_when_positive) {
    Fixture f;
    std::string a = f.put("a.txt", "a");
    Json patch = Json::makeObject();
    patch.set("rating", 1.0);
    // negative expectations behave like 0: no check
    Json ok = f.access->itemMetaSet(f.ctx, "v", a, patch, {}, -1);
    CHECK_EQ(ok.get("version").asInt(0), int64_t(2));
}

int main() { return metatest::runAll("related items and concurrency"); }
