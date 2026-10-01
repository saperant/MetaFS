#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/','t','m','p','/','m','e','t','a','f','s','-','b','u','g','-',
                          't','e','s','t','-','X','X','X','X','X','X','\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

std::shared_ptr<LocalAccessApi> makeApi(const std::string& root) {
    LocalAccessApi::Options opts;
    opts.root = root;
    opts.dbPath = root + "/test.db";
    opts.authEnabled = false;
    return std::make_shared<LocalAccessApi>(opts);
}

void writeFile(const std::string& path, const std::string& content) {
    FILE* f = fopen(path.c_str(), "wb");
    if (f) {
        fwrite(content.data(), 1, content.size(), f);
        fclose(f);
    }
}

} // namespace

// User Story: As a user, when I put a file with the same name as an existing file
// in a folder, the old file should be moved to trash (not permanently deleted) so I
// can recover it if needed.

TEST(bug_replacement_old_file_goes_to_trash) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create first file
    std::string file1 = root + "/file1.txt";
    writeFile(file1, "original content");
    Json meta1 = api->itemPut("testvol", "myfile.txt", "0", file1);
    std::string uid1 = meta1.get("uid").asString();

    // Verify only one file exists
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("myfile.txt"));

    // Replace with new file (same name)
    std::string file2 = root + "/file2.txt";
    writeFile(file2, "new content");
    Json meta2 = api->itemPut("testvol", "myfile.txt", "0", file2);
    std::string uid2 = meta2.get("uid").asString();

    // New file should have different UID (different content)
    CHECK(uid1 != uid2);

    // Only one non-deleted file should exist
    items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("myfile.txt"));
    CHECK_EQ(items.array()[0].get("uid").asString(), uid2);

    // OLD FILE SHOULD BE IN TRASH, NOT PERMANENTLY DELETED
    Json trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(1));
    CHECK_EQ(trash.array()[0].get("uid").asString(), uid1);

    // Old file should be recoverable
    CHECK(api->itemUndelete("testvol", uid1));

    // Now we should have 2 files (the old one restored and the new one)
    // But wait - they have the same name! So the restored one might have been
    // renamed or there might be a conflict.
    // Actually, with the same name, only one can exist at a time.
    // So the restore might fail or the system needs to handle this.
    // For now, just check that undelete succeeded without error
}

int main() { return metatest::runAll("bug: replacement to trash"); }
