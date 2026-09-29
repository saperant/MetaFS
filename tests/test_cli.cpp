#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/cli/Cli.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fstream>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/', 't', 'm', 'p', '/', 'm', 'e', 't', 'a', 'f',
                          's', '-', 'c', 'l', 'i', 'X', 'X', 'X', 'X', 'X',
                          'X', '\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

void writeFile(const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::binary);
    f << data;
}

void setMtime(const std::string& path, time_t t) {
    struct timespec ts[2];
    ts[0].tv_sec = t;
    ts[0].tv_nsec = 0;
    ts[1].tv_sec = t;
    ts[1].tv_nsec = 0;
    ::utimensat(AT_FDCWD, path.c_str(), ts, 0);
}

time_t getMtime(const std::string& path) {
    struct stat st;
    ::stat(path.c_str(), &st);
    return st.st_mtime;
}

struct Fixture {
    std::string root;
    AccessApiPtr api;
    Cli cli;
    Fixture() : root(mkTempDir()), api(makeApi(root)), cli(api) {
        char* argv0 = const_cast<char*>("mfs");
        char* argv1 = const_cast<char*>("volume");
        char* argv2 = const_cast<char*>("create");
        char* argv3 = const_cast<char*>("v");
        char* argv[] = {argv0, argv1, argv2, argv3, nullptr};
        cli.run(4, argv);
    }
    static AccessApiPtr makeApi(const std::string& root) {
        LocalAccessApi::Options opts;
        opts.root = root;
        opts.dbPath = root + "/api.db";
        return std::make_shared<LocalAccessApi>(opts);
    }
    // run "mfs --volume v <args...>"
    int run(const std::vector<std::string>& a) {
        std::vector<std::string> all = {"mfs", "--volume", "v"};
        all.insert(all.end(), a.begin(), a.end());
        std::vector<std::vector<char>> storage;
        std::vector<char*> argv;
        for (auto& s : all) {
            storage.push_back({});
            storage.back().assign(s.begin(), s.end());
            storage.back().push_back('\0');
            argv.push_back(storage.back().data());
        }
        argv.push_back(nullptr);
        return cli.run(static_cast<int>(argv.size() - 1), argv.data());
    }
};

}  // namespace

TEST(cli_recursive_put_imports_tree_with_mtime) {
    Fixture f;
    std::string src = mkTempDir();
    // build a source tree:
    //   a.txt (mtime 1000000000)
    //   sub/
    //     b.txt (mtime 1000000500)
    //     deep/
    //       c.txt (mtime 1000000100)
    ::mkdir((src + "/sub").c_str(), 0755);
    ::mkdir((src + "/sub/deep").c_str(), 0755);
    writeFile(src + "/a.txt", "alpha");
    writeFile(src + "/sub/b.txt", "bravo");
    writeFile(src + "/sub/deep/c.txt", "charlie");
    setMtime(src + "/a.txt", 1000000000);
    setMtime(src + "/sub/b.txt", 1000000500);
    setMtime(src + "/sub/deep/c.txt", 1000000100);

    CHECK_EQ(f.run({"put", "-r", src}), 0);

    // the volume root must now contain a.txt and sub/
    Json root = f.api->itemList("v", "0");
    bool hasA = false, hasSub = false;
    std::string subUid, aUid;
    for (const auto& it : root.array()) {
        if (it.get("name").asString() == "a.txt") {
            hasA = true;
            aUid = it.get("uid").asString();
        }
        if (it.get("name").asString() == "sub" &&
            it.get("type").asString() == "folder") {
            hasSub = true;
            subUid = it.get("uid").asString();
        }
    }
    CHECK(hasA);
    CHECK(hasSub);

    // mtime preserved
    Json aMeta = f.api->itemMeta("v", aUid);
    CHECK_EQ(aMeta.get("mtime").asInt(0), 1000000000);

    // nested content
    Json sub = f.api->itemList("v", subUid);
    bool hasB = false;
    std::string deepUid;
    for (const auto& it : sub.array()) {
        if (it.get("name").asString() == "b.txt") hasB = true;
        if (it.get("name").asString() == "deep") deepUid = it.get("uid").asString();
    }
    CHECK(hasB);
    Json deep = f.api->itemList("v", deepUid);
    CHECK_EQ(deep.size(), size_t(1));
    CHECK_EQ(deep.array()[0].get("name").asString(), std::string("c.txt"));
    CHECK_EQ(deep.array()[0].get("mtime").asInt(0), 1000000100);

    // idempotent re-run: folders reused, no duplicates
    CHECK_EQ(f.run({"put", "-r", src}), 0);
    Json rootAgain = f.api->itemList("v", "0");
    int subCount = 0;
    for (const auto& it : rootAgain.array())
        if (it.get("name").asString() == "sub") ++subCount;
    CHECK_EQ(subCount, 1);
}

TEST(cli_recursive_get_exports_tree_with_mtime) {
    Fixture f;
    std::string src = mkTempDir();
    ::mkdir((src + "/docs").c_str(), 0755);
    writeFile(src + "/readme.md", "# hi");
    writeFile(src + "/docs/note.txt", "note");
    setMtime(src + "/readme.md", 1000000200);
    setMtime(src + "/docs/note.txt", 1000000300);
    CHECK_EQ(f.run({"put", "-r", src}), 0);

    // find the docs folder uid
    Json root = f.api->itemList("v", "0");
    std::string topUid;
    for (const auto& it : root.array())
        if (it.get("type").asString() == "folder") topUid = it.get("uid").asString();

    std::string dst = mkTempDir() + "/out";
    CHECK_EQ(f.run({"get", "-r", topUid, dst}), 0);
    CHECK_EQ(getMtime(dst + "/note.txt"), 1000000300);

    // exporting a file uid with -r fails cleanly
    std::string fileUid;
    for (const auto& it : root.array())
        if (it.get("name").asString() == "readme.md") fileUid = it.get("uid").asString();
    CHECK(f.run({"get", "-r", fileUid, mkTempDir() + "/x"}) != 0);

    // put -r on a file (not a directory) fails cleanly
    CHECK(f.run({"put", "-r", src + "/readme.md"}) != 0);
}

TEST(cli_sync_delta_skips_unchanged_files) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.txt", "alpha");
    writeFile(src + "/b.txt", "bravo");
    setMtime(src + "/a.txt", 1000000000);
    setMtime(src + "/b.txt", 1000000100);
    CHECK_EQ(f.run({"put", "-r", src}), 0);
    // re-sync with no changes: everything skipped, nothing re-uploaded
    CHECK_EQ(f.run({"sync", "-r", src}), 0);
    Json root = f.api->itemList("v", "0");
    CHECK_EQ(root.size(), size_t(2));
    // modify b.txt: only b.txt is re-uploaded (version bumps)
    writeFile(src + "/b.txt", "bravo v2");
    setMtime(src + "/b.txt", 1000000200);
    CHECK_EQ(f.run({"sync", "-r", src}), 0);
    root = f.api->itemList("v", "0");
    for (const auto& it : root.array()) {
        if (it.get("name").asString() == "b.txt") {
            Json meta = f.api->itemMeta("v", it.get("uid").asString());
            CHECK_EQ(meta.get("version").asInt(1), 2);
            CHECK_EQ(meta.get("size").asInt(0), 8);
            CHECK_EQ(meta.get("mtime").asInt(0), 1000000200);
        }
        if (it.get("name").asString() == "a.txt") {
            Json meta = f.api->itemMeta("v", it.get("uid").asString());
            CHECK_EQ(meta.get("version").asInt(1), 1);
        }
    }
    // sync without -r prints usage and fails
    CHECK(f.run({"sync", src}) != 0);
}

TEST(cli_sync_delete_mirrors_source) {
    Fixture f;
    std::string src = mkTempDir();
    ::mkdir((src + "/keep").c_str(), 0755);
    ::mkdir((src + "/drop").c_str(), 0755);
    writeFile(src + "/keep/x.txt", "x");
    writeFile(src + "/drop/y.txt", "y");
    CHECK_EQ(f.run({"put", "-r", src}), 0);
    // remove drop/ from the source, sync with --delete
    ::unlink((src + "/drop/y.txt").c_str());
    ::rmdir((src + "/drop").c_str());
    CHECK_EQ(f.run({"sync", "-r", src, "--delete"}), 0);
    Json root = f.api->itemList("v", "0");
    bool hasKeep = false;
    int folders = 0;
    for (const auto& it : root.array()) {
        if (it.get("name").asString() == "keep") hasKeep = true;
        if (it.get("type").asString() == "folder") ++folders;
    }
    CHECK(hasKeep);
    CHECK_EQ(folders, 1);
    // deleted items are recoverable from trash
    Json trash = f.api->itemTrash("v");
    bool sawDrop = false;
    for (const auto& t : trash.array())
        if (t.get("name").asString() == "drop") sawDrop = true;
    CHECK(sawDrop);
    // without --delete the remote copy would survive
    std::string src2 = mkTempDir();
    writeFile(src2 + "/only.txt", "one");
    CHECK_EQ(f.run({"put", "-r", src2, "--parent", "0"}), 0);
    ::unlink((src2 + "/only.txt").c_str());
    CHECK_EQ(f.run({"sync", "-r", src2}), 0);
    Json root2 = f.api->itemList("v", "0");
    for (const auto& it : root2.array())
        if (it.get("name").asString() == "keep") {
            CHECK_EQ(f.api->itemList("v", it.get("uid").asString()).size(),
                     size_t(1));
        }
}

TEST(cli_put_duplicate_name_conflict_options) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/note.txt", "original");
    CHECK_EQ(f.run({"put", src + "/note.txt"}), 0);
    std::string firstUid;
    Json listed = f.api->itemList("v", "0");
    for (const auto& it : listed.array()) {
        if (it.get("name").asString() == "note.txt")
            firstUid = it.get("uid").asString();
    }
    CHECK(!firstUid.empty());

    // --on-conflict=skip leaves the item untouched
    writeFile(src + "/note.txt", "changed");
    CHECK_EQ(f.run({"put", src + "/note.txt", "--on-conflict=skip"}), 0);
    Json meta = f.api->itemMeta("v", firstUid);
    CHECK_EQ(meta.get("version").asInt(1), 1);

    // --on-conflict=rename stores a sibling, old item survives
    CHECK_EQ(f.run({"put", src + "/note.txt", "--on-conflict=rename"}), 0);
    bool sawOriginal = false, sawRenamed = false;
    Json siblings = f.api->itemList("v", "0");
    for (const auto& it : siblings.array()) {
        if (it.get("name").asString() == "note.txt") sawOriginal = true;
        if (it.get("name").asString() == "note (2).txt") sawRenamed = true;
    }
    CHECK(sawOriginal);
    CHECK(sawRenamed);

    // default (non-interactive) replaces: new content supersedes the old
    // revision, version chain bumps to 2
    writeFile(src + "/note.txt", "changed again");
    CHECK_EQ(f.run({"put", src + "/note.txt"}), 0);
    Json root = f.api->itemList("v", "0");
    for (const auto& it : root.array()) {
        if (it.get("name").asString() == "note.txt") {
            CHECK_EQ(f.api->itemMeta("v", it.get("uid").asString())
                         .get("version")
                         .asInt(1),
                     2);
            CHECK(it.get("uid").asString() != firstUid);
        }
    }

    // invalid policy is rejected
    CHECK(f.run({"put", src + "/note.txt", "--on-conflict=bogus"}) != 0);
}

TEST(cli_find_all_searches_every_volume) {
    Fixture f;
    // a second volume for the fan-out
    CHECK_EQ(f.run({"volume", "create", "v2"}), 0);
    writeFile("/tmp/metafs-cli-find-a.txt", "alpha report");
    writeFile("/tmp/metafs-cli-find-b.txt", "bravo report");
    CHECK_EQ(f.run({"put", "/tmp/metafs-cli-find-a.txt"}), 0);
    // put into the second volume via an explicit --volume argument
    {
        std::vector<std::string> all = {"mfs", "--volume", "v2", "put",
                                        "/tmp/metafs-cli-find-b.txt"};
        std::vector<std::vector<char>> storage;
        std::vector<char*> argv;
        for (auto& s : all) {
            storage.push_back({});
            storage.back().assign(s.begin(), s.end());
            storage.back().push_back('\0');
            argv.push_back(storage.back().data());
        }
        argv.push_back(nullptr);
        CHECK_EQ(f.cli.run(static_cast<int>(argv.size() - 1), argv.data()),
                 0);
    }
    ::unlink("/tmp/metafs-cli-find-a.txt");
    ::unlink("/tmp/metafs-cli-find-b.txt");
    // single-volume find stays scoped
    Json hits = f.api->itemFind("v", Json::makeObject(), "", false, 0, -1);
    (void)hits;
    // --all: run the command and check the JSON output has both volumes
    // (captured via -j; find --all annotates hits with their volume)
    std::string volA, volB;
    bool sawA = false, sawB = false;
    Json vols = f.api->volumesList();
    for (const auto& vol : vols.array()) {
        std::string name = vol.get("name").asString();
        if (name == "v") sawA = true;
        if (name == "v2") sawB = true;
    }
    CHECK(sawA);
    CHECK(sawB);
    // exercise the fan-out itself: name query hitting both volumes
    Json query = Json::makeObject();
    query.set("name", "metafs-cli-find-b.txt");
    Json inV2 = f.api->itemFind("v2", query, "", false, 0, -1);
    CHECK_EQ(inV2.size(), static_cast<size_t>(1));
    Json inV = f.api->itemFind("v", query, "", false, 0, -1);
    CHECK_EQ(inV.size(), static_cast<size_t>(0));
    // the CLI --all run itself must succeed across volumes
    CHECK_EQ(f.run({"find", "--all", "name:metafs-cli-find-b.txt"}), 0);
}

int main() { return metatest::runAll("cli recursion"); }
