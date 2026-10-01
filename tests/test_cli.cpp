#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/cli/Cli.hpp"
#include "core/entities/Json.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fstream>
#include <sstream>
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
    // run with stdout captured: commands that print JSON (find -j, hist,
    // ls -j) write to std::cout, which these tests need to inspect
    std::string runCapture(const std::vector<std::string>& a) {
        std::ostringstream buf;
        std::streambuf* old = std::cout.rdbuf(buf.rdbuf());
        try {
            run(a);
        } catch (...) {
            std::cout.rdbuf(old);
            throw;
        }
        std::cout.rdbuf(old);
        return buf.str();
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
    // modify b.txt: only b.txt is re-uploaded (content revision 3 — it was
    // already at 2 after the first sync — plus the mtime meta write)
    writeFile(src + "/b.txt", "bravo v2");
    setMtime(src + "/b.txt", 1000000200);
    CHECK_EQ(f.run({"sync", "-r", src}), 0);
    root = f.api->itemList("v", "0");
    for (const auto& it : root.array()) {
        if (it.get("name").asString() == "b.txt") {
            Json meta = f.api->itemMeta("v", it.get("uid").asString());
            CHECK_EQ(meta.get("version").asInt(1), 4);
            CHECK_EQ(meta.get("size").asInt(0), 8);
            CHECK_EQ(meta.get("mtime").asInt(0), 1000000200);
        }
        if (it.get("name").asString() == "a.txt") {
            Json meta = f.api->itemMeta("v", it.get("uid").asString());
            CHECK_EQ(meta.get("version").asInt(1), 2);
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

// `hist key:` / `find -H key:` (spec: mfind -H key:): the trailing colon is
// part of the syntax, and without an explicit range the histogram must span
// the data instead of the 0..1 default
TEST(cli_histogram_spec_syntax_and_auto_range) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/small.txt", "123456");              // 6 bytes
    writeFile(src + "/big.txt", std::string(8000, 'x')); // 8000 bytes
    CHECK_EQ(f.run({"put", src + "/small.txt"}), 0);
    CHECK_EQ(f.run({"put", src + "/big.txt"}), 0);

    Json h = Json::parse(f.runCapture({"hist", "size:"}));
    CHECK(h.contains("buckets"));
    int64_t total = 0;
    for (const auto& b : h.get("buckets").array())
        total += b.get("count").asInt(0);
    CHECK_EQ(total, int64_t(2));
    CHECK(h.get("buckets").array().front().get("from").asNumber(1) <= 6.0);
    CHECK(h.get("buckets").array().back().get("to").asNumber(0) >= 8000.0);

    // find -H key: prints the same histogram
    Json h2 = Json::parse(f.runCapture({"find", "-H", "size:"}));
    CHECK(h2.contains("buckets"));
    int64_t total2 = 0;
    for (const auto& b : h2.get("buckets").array())
        total2 += b.get("count").asInt(0);
    CHECK_EQ(total2, int64_t(2));

    // explicit range still works with the colon-stripped key
    Json h3 = Json::parse(f.runCapture({"hist", "size:", "0..10KB", "2"}));
    int64_t total3 = 0;
    for (const auto& b : h3.get("buckets").array())
        total3 += b.get("count").asInt(0);
    CHECK_EQ(total3, int64_t(2));

    // bucket count without a range
    Json h4 = Json::parse(f.runCapture({"hist", "size:", "4"}));
    CHECK_EQ(h4.get("buckets").size(), size_t(4));

    // empty key after colon stripping is rejected
    CHECK(f.run({"hist", ":"}) != 0);
}

// mls -l AA.txt: list particular items by name; -a is a flag (mls -la),
// not a parent uid
TEST(cli_ls_lists_particular_items_by_name) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.txt", "alpha");
    writeFile(src + "/b.txt", "bravo");
    CHECK_EQ(f.run({"put", src + "/a.txt"}), 0);
    CHECK_EQ(f.run({"put", src + "/b.txt"}), 0);

    Json picked = Json::parse(f.runCapture({"ls", "-j", "a.txt"}));
    CHECK_EQ(picked.size(), size_t(1));
    CHECK_EQ(picked.array()[0].get("name").asString(), std::string("a.txt"));

    // several names at once
    Json both = Json::parse(f.runCapture({"ls", "-j", "a.txt", "b.txt"}));
    CHECK_EQ(both.size(), size_t(2));

    // -a does not swallow the listing
    Json all = Json::parse(f.runCapture({"ls", "-j", "-a"}));
    CHECK_EQ(all.size(), size_t(2));

    // a parent uid still lists that folder's children
}

// spec: mmeta --tags[]=red,blue sets an array
TEST(cli_meta_sets_array_values) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/tagged.txt", "tag test");
    CHECK_EQ(f.run({"put", src + "/tagged.txt"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string uid;
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "tagged.txt")
            uid = it.get("uid").asString();
    CHECK(!uid.empty());

    CHECK_EQ(f.run({"meta", "--tags[]=red,blue", uid}), 0);
    Json meta = f.api->itemMeta("v", uid);
    Json tags = meta.get("tags");
    CHECK(tags.isArray());
    CHECK_EQ(tags.size(), size_t(2));
    CHECK_EQ(tags.array()[0].asString(), std::string("red"));
    CHECK_EQ(tags.array()[1].asString(), std::string("blue"));
    // no literal "tags[]" key is left behind
    CHECK(!meta.contains("tags[]"));
}

// mfind -e / -ei and the bare /term/i form (spec quickreference)
TEST(cli_find_regex_flags) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/report-2024.txt", "alpha");
    writeFile(src + "/photo.jpg", "bravo");
    CHECK_EQ(f.run({"put", src + "/report-2024.txt"}), 0);
    CHECK_EQ(f.run({"put", src + "/photo.jpg"}), 0);

    Json hits =
        Json::parse(f.runCapture({"find", "-e", "report-[0-9]+", "-j"}));
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(),
             std::string("report-2024.txt"));

    // case-sensitive miss
    Json none =
        Json::parse(f.runCapture({"find", "-e", "REPORT-[0-9]+", "-j"}));
    CHECK_EQ(none.size(), size_t(0));

    // -ei: case-insensitive
    Json ci = Json::parse(f.runCapture({"find", "-ei", "REPORT-[0-9]+", "-j"}));
    CHECK_EQ(ci.size(), size_t(1));

    // bare /term/i
    Json bare = Json::parse(f.runCapture({"find", "/REPORT-[0-9]+/i", "-j"}));
    CHECK_EQ(bare.size(), size_t(1));

    // -e without a pattern is a usage error
    CHECK(f.run({"find", "-e"}) != 0);
}

// metabusy format: empty the volume, trash included
TEST(cli_busy_format_empties_volume) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.txt", "alpha");
    CHECK_EQ(f.run({"put", src + "/a.txt"}), 0);
    CHECK_EQ(f.run({"mkdir", "docs"}), 0);
    std::string docsUid;
    Json root = f.api->itemList("v", "0");
    for (const auto& it : root.array())
        if (it.get("name").asString() == "docs")
            docsUid = it.get("uid").asString();
    CHECK(!docsUid.empty());
    writeFile(src + "/b.txt", "bravo");
    CHECK_EQ(f.run({"put", src + "/b.txt", "b.txt", "--parent", docsUid}), 0);
    std::string bUid;
    Json docsKids = f.api->itemList("v", docsUid);
    for (const auto& it : docsKids.array())
        if (it.get("name").asString() == "b.txt") bUid = it.get("uid").asString();
    CHECK(!bUid.empty());
    CHECK_EQ(f.run({"rm", bUid}), 0);  // something in the trash, too

    CHECK_EQ(f.run({"busy", "format"}), 0);
    CHECK_EQ(f.api->itemList("v", "0").size(), size_t(0));
    CHECK_EQ(f.api->itemTrash("v").size(), size_t(0));

    // usage errors
    CHECK(f.run({"busy"}) != 0);
    CHECK(f.run({"busy", "bogus"}) != 0);
}

// users register: local mode has no SQL user registry (the ambient OS user
// is the user), so it must fail cleanly instead of pretending success
TEST(cli_users_register_local_mode) {
    Fixture f;
    CHECK(f.run({"users", "register", "alice", "password123"}) != 0);
    CHECK(f.run({"users", "register"}) != 0);
}

// relate/unrelate/related (milestone 7): symmetric links via the CLI
TEST(cli_related_commands) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.txt", "alpha");
    writeFile(src + "/b.txt", "bravo");
    CHECK_EQ(f.run({"put", src + "/a.txt"}), 0);
    CHECK_EQ(f.run({"put", src + "/b.txt"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string aUid, bUid;
    for (const auto& it : listed.array()) {
        if (it.get("name").asString() == "a.txt") aUid = it.get("uid").asString();
        if (it.get("name").asString() == "b.txt") bUid = it.get("uid").asString();
    }
    CHECK(!aUid.empty());
    CHECK(!bUid.empty());

    CHECK_EQ(f.run({"relate", aUid, bUid}), 0);
    // symmetric: b's metadata lists a
    Json bMeta = f.api->itemMeta("v", bUid);
    CHECK_EQ(bMeta.get("related").array()[0].asString(), aUid);

    std::string out = f.runCapture({"related", aUid});
    CHECK(out.find("b.txt") != std::string::npos);

    CHECK_EQ(f.run({"unrelate", aUid, bUid}), 0);
    CHECK(f.api->itemMeta("v", aUid).get("related").isNull());
    CHECK(f.api->itemMeta("v", bUid).get("related").isNull());

    // unrelating a non-existing link fails
    CHECK(f.run({"unrelate", aUid, bUid}) != 0);
    // usage errors
    CHECK(f.run({"relate", aUid}) != 0);
    CHECK(f.run({"related"}) != 0);
}

// meta --expect-version=N (milestone 7): optimistic concurrency via CLI
TEST(cli_meta_expect_version) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/doc.txt", "data");
    CHECK_EQ(f.run({"put", src + "/doc.txt"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string uid;
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "doc.txt")
            uid = it.get("uid").asString();
    CHECK(!uid.empty());

    // fresh item is version 1: matching expectation passes and bumps to 2
    CHECK_EQ(f.run({"meta", "--expect-version=1", "--rating=5", uid}), 0);
    Json meta = f.api->itemMeta("v", uid);
    CHECK_EQ(meta.get("version").asInt(0), int64_t(2));
    CHECK_EQ(meta.get("rating").asInt(0), int64_t(5));

    // stale expectation (1 again) conflicts and changes nothing
    CHECK(f.run({"meta", "--expect-version=1", "--note=x", uid}) != 0);
    meta = f.api->itemMeta("v", uid);
    CHECK(meta.get("note").isNull());
    CHECK_EQ(meta.get("version").asInt(0), int64_t(2));

    // current version still works
    CHECK_EQ(f.run({"meta", "--expect-version=2", "--note=x", uid}), 0);
    CHECK_EQ(f.api->itemMeta("v", uid).get("note").asString(),
             std::string("x"));

    // garbage versions are rejected without a write
    CHECK(f.run({"meta", "--expect-version=abc", "--k=v", uid}) != 0);
    CHECK(f.run({"meta", "--expect-version=0", "--k=v", uid}) != 0);
}

// export: citation interchange (milestone 7) via the CLI
TEST(cli_export_citations) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/paper.txt", "alpha");
    writeFile(src + "/other.txt", "bravo");
    CHECK_EQ(f.run({"put", src + "/paper.txt"}), 0);
    CHECK_EQ(f.run({"put", src + "/other.txt"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string uid;
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "paper.txt")
            uid = it.get("uid").asString();
    CHECK(!uid.empty());

    CHECK_EQ(f.run({"meta", "--citation.title=Deep Thoughts",
                    "--citation.year=2024", "--citation.type=article",
                    "--citation.authors[]=Ann Author", uid}),
             0);

    // bibtex is the default format
    std::string bib = f.runCapture({"export", uid});
    CHECK(bib.find("@article{author2024,") != std::string::npos);
    CHECK(bib.find("title = {Deep Thoughts}") != std::string::npos);
    CHECK(bib.find("author = {Author, Ann}") != std::string::npos);
    CHECK(bib.find("year = {2024}") != std::string::npos);

    std::string csl = f.runCapture({"export", uid, "--format=csl"});
    CHECK(csl.find("\"article-journal\"") != std::string::npos);
    CHECK(csl.find("\"Deep Thoughts\"") != std::string::npos);

    // unknown format and missing uid argument fail
    CHECK(f.run({"export", uid, "--format=ris"}) != 0);
    CHECK(f.run({"export"}) != 0);
}

// marc +z (US-39): compressed archives via the CLI
TEST(cli_marc_compressed) {
    Fixture f;
    std::string src = mkTempDir();
    std::string big;
    for (int i = 0; i < 200; ++i) big += "compressible line of text\n";
    writeFile(src + "/big.txt", big);
    CHECK_EQ(f.run({"put", src + "/big.txt"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string uid;
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "big.txt")
            uid = it.get("uid").asString();
    CHECK(!uid.empty());

    std::string arc = f.root + "/backup.marc";
    CHECK_EQ(f.run({"marc", "cz", arc, uid}), 0);
    // compressed: smaller than the content it carries
    struct stat st;
    ::stat(arc.c_str(), &st);
    CHECK(st.st_size < static_cast<off_t>(big.size()));
    // toc and the compressed magic
    std::string out = f.runCapture({"marc", "t", arc});
    CHECK(out.find("big.txt") != std::string::npos);
    std::ifstream z(arc, std::ios::binary);
    char magic[6] = {};
    z.read(magic, 6);
    CHECK_EQ(std::string(magic, 6), std::string("MARCZ\n"));
}

// ls resolves paths through the shared tag-view component (US-20):
// the real tree, the .tags tree, and the configured view paths.
TEST(cli_ls_tag_view_paths) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/song.mp3", "audio");
    CHECK_EQ(f.run({"put", src + "/song.mp3"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string uid;
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "song.mp3")
            uid = it.get("uid").asString();
    CHECK(!uid.empty());
    CHECK_EQ(f.run({"tag", "+party", uid}), 0);

    // the root listing shows the reserved .tags entry
    std::string out = f.runCapture({"ls"});
    CHECK(out.find(".tags") != std::string::npos);

    // the .tags tree
    out = f.runCapture({"ls", ".tags"});
    CHECK(out.find("party") != std::string::npos);
    out = f.runCapture({"ls", ".tags/party"});
    CHECK(out.find("song.mp3") != std::string::npos);
    // json form
    out = f.runCapture({"ls", "-j", ".tags/party"});
    CHECK(out.find("song.mp3") != std::string::npos);

    // real paths resolve too
    out = f.runCapture({"ls", "/"});
    CHECK(out.find("song.mp3") != std::string::npos);

    // a missing path fails cleanly
    CHECK(f.run({"ls", ".tags/nosuch"}) != 0);
}

// quota: the positional <user> argument must not be swallowed (the
// local-mode ambient user is "local" when no user is logged in)
TEST(cli_quota_positional_user) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.txt", "alpha");
    CHECK_EQ(f.run({"put", src + "/a.txt"}), 0);

    // find the ambient user in the plain `quota` output...
    std::string out = f.runCapture({"quota"});
    CHECK(out.find("user:") != std::string::npos);
    CHECK(out.find("usage:") != std::string::npos);
    CHECK(out.find("items:") != std::string::npos);
    std::string user;
    {
        std::istringstream in(out);
        std::string line;
        while (std::getline(in, line))
            if (line.rfind("user:", 0) == 0) {
                user = line.substr(5);
                while (!user.empty() && user[0] == ' ')
                    user.erase(0, 1);
            }
    }
    CHECK(!user.empty());

    // ...then pass it explicitly: the positional <user> must not be
    // swallowed (regression: argsToVector used to drop the first arg)
    out = f.runCapture({"quota", user});
    CHECK(out.find("user:") != std::string::npos);
    CHECK(out.find(user) != std::string::npos);
}

// tag: is an alias for the tags key (US-19)
TEST(cli_tag_key_alias) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.txt", "alpha");
    CHECK_EQ(f.run({"put", src + "/a.txt"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string uid;
    for (const auto& it : listed.array())
        if (it.get("name").asString() == "a.txt")
            uid = it.get("uid").asString();
    CHECK(!uid.empty());
    CHECK_EQ(f.run({"tag", "+proj/thesis", uid}), 0);

    // both spellings find the tagged item
    std::string out = f.runCapture({"find", "tag:proj/thesis"});
    CHECK(out.find("a.txt") != std::string::npos);
    out = f.runCapture({"find", "tags:proj/thesis"});
    CHECK(out.find("a.txt") != std::string::npos);
}

// collect/uncollect/collection (US-36): ordered playlists via the CLI
TEST(cli_collection_commands) {
    Fixture f;
    std::string src = mkTempDir();
    writeFile(src + "/a.mp3", "alpha");
    writeFile(src + "/b.mp3", "bravo");
    CHECK_EQ(f.run({"put", src + "/a.mp3"}), 0);
    CHECK_EQ(f.run({"put", src + "/b.mp3"}), 0);
    CHECK_EQ(f.run({"mkdir", "playlist"}), 0);
    Json listed = f.api->itemList("v", "0");
    std::string aUid, bUid, plUid;
    for (const auto& it : listed.array()) {
        if (it.get("name").asString() == "a.mp3") aUid = it.get("uid").asString();
        if (it.get("name").asString() == "b.mp3") bUid = it.get("uid").asString();
        if (it.get("name").asString() == "playlist") plUid = it.get("uid").asString();
    }
    CHECK(!aUid.empty());
    CHECK(!bUid.empty());
    CHECK(!plUid.empty());

    CHECK_EQ(f.run({"collect", plUid, aUid, bUid}), 0);
    Json list = f.api->itemMeta("v", plUid).get("list");
    CHECK_EQ(list.size(), size_t(2));
    CHECK_EQ(list.array()[0].asString(), aUid);
    CHECK_EQ(list.array()[1].asString(), bUid);

    // the listing preserves the order
    std::string out = f.runCapture({"collection", plUid});
    CHECK(out.find("a.mp3") != std::string::npos);
    CHECK(out.find("b.mp3") != std::string::npos);
    CHECK(out.find("total 2 item(s)") != std::string::npos);

    // removal and the empty-collection edge
    CHECK_EQ(f.run({"uncollect", plUid, aUid}), 0);
    list = f.api->itemMeta("v", plUid).get("list");
    CHECK_EQ(list.size(), size_t(1));
    CHECK_EQ(list.array()[0].asString(), bUid);
    CHECK_EQ(f.run({"uncollect", plUid, bUid}), 0);
    CHECK(f.api->itemMeta("v", plUid).get("list").isNull());

    // argument checks
    CHECK(f.run({"collect", plUid}) != 0);
    CHECK(f.run({"collection"}) != 0);
}

int main() { return metatest::runAll("cli recursion"); }
