#include "TestMain.hpp"
#include "adapters/extractors/CommandSemanticsProvider.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"
#include "core/usecases/AccessService.hpp"
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 's', 'e', 'm', 'X', 'X', 'X', 'X', 'X',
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
    std::string put(const std::string& name, const std::string& data,
                    const std::string& mime) {
        Json meta = access->itemPut(ctx, "v", "0", name,
                                    reinterpret_cast<const uint8_t*>(
                                        data.data()),
                                    static_cast<int64_t>(data.size()), mime);
        return meta.get("uid").asString();
    }
};

}  // namespace

TEST(analyze_merges_semantics) {
    Fixture f;
    auto sp = std::make_shared<extract::CommandSemanticsProvider>(
        "vision", std::vector<std::string>{"image/*"},
        "printf '{\"faces\":[{\"name\":\"grandma\"}],"
        "\"objects\":[{\"label\":\"cake\",\"score\":0.9}]}'");
    f.access->setSemanticsProvider(sp);
    std::string uid = f.put("photo.jpg", "jpegbytes", "image/jpeg");
    Json meta = f.access->itemAnalyze(f.ctx, "v", uid);
    Json sem = meta.get("semantics");
    CHECK_EQ(sem.get("faces").array()[0].get("name").asString(),
             "grandma");
    CHECK_EQ(sem.get("objects").array()[0].get("label").asString(), "cake");
}

TEST(analyze_preserves_existing_semantics) {
    Fixture f;
    auto sp = std::make_shared<extract::CommandSemanticsProvider>(
        "vision", std::vector<std::string>{"image/*"},
        "printf '{\"objects\":[{\"label\":\"dog\"}]}'");
    f.access->setSemanticsProvider(sp);
    std::string uid = f.put("photo.jpg", "jpegbytes", "image/jpeg");
    Json first = f.access->itemAnalyze(f.ctx, "v", uid);
    CHECK_EQ(first.get("semantics").get("objects").array()[0]
                 .get("label")
                 .asString(),
             "dog");

    auto sp2 = std::make_shared<extract::CommandSemanticsProvider>(
        "vision", std::vector<std::string>{"image/*"},
        "printf '{\"sentiments\":{\"value\":\"happy\"}}'");
    f.access->setSemanticsProvider(sp2);
    Json second = f.access->itemAnalyze(f.ctx, "v", uid);
    Json sem = second.get("semantics");
    CHECK_EQ(sem.get("objects").array()[0].get("label").asString(), "dog");
    CHECK_EQ(sem.get("sentiments").get("value").asString(), "happy");
}

TEST(analyze_without_provider_fails) {
    Fixture f;
    std::string uid = f.put("photo.jpg", "jpegbytes", "image/jpeg");
    bool threw = false;
    try {
        f.access->itemAnalyze(f.ctx, "v", uid);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(analyze_wrong_mime_fails) {
    Fixture f;
    auto sp = std::make_shared<extract::CommandSemanticsProvider>(
        "vision", std::vector<std::string>{"image/*"}, "printf '{}'");
    f.access->setSemanticsProvider(sp);
    std::string uid = f.put("note.txt", "plain text", "text/plain");
    bool threw = false;
    try {
        f.access->itemAnalyze(f.ctx, "v", uid);
    } catch (const Error&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(provider_mime_pattern_matching) {
    Fixture f;
    auto sp = std::make_shared<extract::CommandSemanticsProvider>(
        "vision", std::vector<std::string>{"image/*"}, "printf '{}'");
    CHECK(sp->applies("image/png"));
    CHECK(sp->applies("IMAGE/JPEG"));
    CHECK(!sp->applies("text/plain"));
}

TEST(credentials_from_env) {
    ::setenv("METAFS_CLOUD_VISION", "test-key-123", 1);
    CHECK_EQ(extract::cloudCredentials("vision"), "test-key-123");
    CHECK_EQ(extract::cloudCredentials("Vision"), "test-key-123");
    ::unsetenv("METAFS_CLOUD_VISION");
}

TEST(credentials_from_config_home) {
    ::unsetenv("METAFS_CLOUD_VISION");
    std::string home = mkTempDir();
    std::string cfg = home + "/metafs";
    ::mkdir(cfg.c_str(), 0755);
    FILE* f = std::fopen((cfg + "/vision").c_str(), "w");
    std::fputs("file-key-456\n", f);
    std::fclose(f);
    std::string oldXdg, oldHome;
    const char* x;
    if ((x = ::getenv("XDG_CONFIG_HOME"))) oldXdg = x;
    if ((x = ::getenv("HOME"))) oldHome = x;
    ::setenv("XDG_CONFIG_HOME", home.c_str(), 1);
    CHECK_EQ(extract::cloudCredentials("vision"), "file-key-456");
    if (oldXdg.empty())
        ::unsetenv("XDG_CONFIG_HOME");
    else
        ::setenv("XDG_CONFIG_HOME", oldXdg.c_str(), 1);
    if (!oldHome.empty()) (void)oldHome;
}

TEST(credentials_from_directory_key_file) {
    ::unsetenv("METAFS_CLOUD_VISION");
    std::string home = mkTempDir();
    std::string cfg = home + "/metafs/vision";
    ::mkdir((home + "/metafs").c_str(), 0755);
    ::mkdir(cfg.c_str(), 0755);
    FILE* f = std::fopen((cfg + "/key").c_str(), "w");
    std::fputs("dir-key-789\n", f);
    std::fclose(f);
    std::string oldXdg;
    const char* x;
    if ((x = ::getenv("XDG_CONFIG_HOME"))) oldXdg = x;
    ::setenv("XDG_CONFIG_HOME", home.c_str(), 1);
    CHECK_EQ(extract::cloudCredentials("vision"), "dir-key-789");
    if (oldXdg.empty())
        ::unsetenv("XDG_CONFIG_HOME");
    else
        ::setenv("XDG_CONFIG_HOME", oldXdg.c_str(), 1);
}

int main() { return metatest::runAll("semantics"); }
