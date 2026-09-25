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

int main() { return metatest::runAll("cli recursion"); }
