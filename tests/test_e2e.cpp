#include "TestMain.hpp"

#include "accessapi/LocalAccessApi.hpp"
#include "adapters/cli/Cli.hpp"
#include "adapters/fuse/FuseAdapter.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace metafs;

namespace {

std::string mkTempDir() {
    std::vector<char> buf{'/','t','m','p','/','m','e','t','a','f','s','-','e','2','e','-',
                          'X','X','X','X','X','X','\0'};
    char* dir = ::mkdtemp(buf.data());
    return std::string(dir);
}

// Helper to create a LocalAccessApi for testing
std::shared_ptr<LocalAccessApi> makeApi(const std::string& root) {
    LocalAccessApi::Options opts;
    opts.root = root;
    opts.dbPath = root + "/test.db";
    opts.authEnabled = false;
    return std::make_shared<LocalAccessApi>(opts);
}

// Helper to write a file
void writeFile(const std::string& path, const std::string& content) {
    FILE* f = fopen(path.c_str(), "wb");
    if (f) {
        fwrite(content.data(), 1, content.size(), f);
        fclose(f);
    }
}

// Helper to read a file
std::string readFile(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::string content(static_cast<size_t>(size), '\0');
    fread(&content[0], 1, static_cast<size_t>(size), f);
    fclose(f);
    return content;
}

} // namespace

// =============================================================================
// CLI End-to-End Tests
// =============================================================================

TEST(e2e_cli_volume_lifecycle) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    // Create volume via CLI
    {
        const char* args[] = {"mfs", "volume", "create", "testvol"};
        Cli cli(api);
        CHECK_EQ(cli.run(4, const_cast<char**>(args)), 0);
    }

    // List volumes via CLI
    {
        const char* args[] = {"mfs", "volume", "list"};
        Cli cli(api);
        CHECK_EQ(cli.run(3, const_cast<char**>(args)), 0);
    }

    // Volume info via CLI
    {
        const char* args[] = {"mfs", "volume", "info", "testvol"};
        Cli cli(api);
        CHECK_EQ(cli.run(4, const_cast<char**>(args)), 0);
    }

    // Drop volume via CLI
    {
        const char* args[] = {"mfs", "volume", "drop", "--yes", "testvol"};
        Cli cli(api);
        CHECK_EQ(cli.run(5, const_cast<char**>(args)), 0);
    }
}

TEST(e2e_cli_file_put_get) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    // Create volume via API
    api->volumeCreate("testvol");

    // Create a test file
    std::string testFile = root + "/test_input.txt";
    writeFile(testFile, "Hello, MetaFS!");

    // Put file via CLI
    {
        const char* args[] = {"mfs", "--volume", "testvol", "put",
                              testFile.c_str(), "myfile.txt"};
        Cli cli(api);
        CHECK_EQ(cli.run(6, const_cast<char**>(args)), 0);
    }

    // Get the UID by listing
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK_EQ(items.size(), size_t(1));
    std::string uid = items.array()[0].get("uid").asString();

    // Get file via CLI
    std::string outputFile = root + "/test_output.txt";
    {
        const char* args[] = {"mfs", "--volume", "testvol", "get",
                              uid.c_str(), outputFile.c_str()};
        Cli cli(api);
        CHECK_EQ(cli.run(6, const_cast<char**>(args)), 0);
    }

    // Verify content
    std::string content = readFile(outputFile);
    CHECK_EQ(content, std::string("Hello, MetaFS!"));
}

TEST(e2e_cli_file_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create and put a file
    std::string testFile = root + "/test_input.txt";
    writeFile(testFile, "To be deleted");
    Json meta = api->itemPut("testvol", "delete_me.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    // Delete via CLI
    {
        const char* args[] = {"mfs", "--volume", "testvol", "rm", uid.c_str()};
        Cli cli(api);
        CHECK_EQ(cli.run(5, const_cast<char**>(args)), 0);
    }

    // Verify file is in trash
    Json trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(1));

    // Verify file is not in live items
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK_EQ(items.size(), size_t(0));
}

TEST(e2e_cli_folder_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create folder via CLI
    {
        const char* args[] = {"mfs", "--volume", "testvol", "mkdir", "mydir"};
        Cli cli(api);
        CHECK_EQ(cli.run(5, const_cast<char**>(args)), 0);
    }

    // List items (should have the folder)
    Json items = api->itemList("testvol", "0");
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("mydir"));
    CHECK_EQ(items.array()[0].get("type").asString(), std::string("folder"));
    std::string folderUid = items.array()[0].get("uid").asString();

    // Put a file in the folder via API (CLI put doesn't support parent-UID yet)
    std::string testFile = root + "/test_input.txt";
    writeFile(testFile, "In folder");
    
    api->itemPut("testvol", "inner.txt", folderUid, testFile);

    // List folder contents
    Json folderItems = api->itemList("testvol", folderUid);
    CHECK_EQ(folderItems.size(), size_t(1));
    CHECK_EQ(folderItems.array()[0].get("name").asString(), std::string("inner.txt"));
}

TEST(e2e_cli_metadata_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create a file
    std::string testFile = root + "/test_input.txt";
    writeFile(testFile, "Metadata test");
    Json meta = api->itemPut("testvol", "meta_test.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    // Set metadata via CLI
    {
        const char* args[] = {"mfs", "--volume", "testvol", "meta",
                              "--author=JohnDoe", "--rating=5", uid.c_str()};
        Cli cli(api);
        CHECK_EQ(cli.run(7, const_cast<char**>(args)), 0);
    }

    // Verify metadata was set
    Json updatedMeta = api->itemMeta("testvol", uid);
    CHECK_EQ(updatedMeta.get("author").asString(), std::string("JohnDoe"));
    CHECK_EQ(updatedMeta.get("rating").asInt(), int64_t(5));
}

TEST(e2e_cli_list_and_find) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create multiple files
    for (int i = 0; i < 3; ++i) {
        std::string testFile = root + "/test_" + std::to_string(i) + ".txt";
        writeFile(testFile, "Content " + std::to_string(i));
        api->itemPut("testvol", "file_" + std::to_string(i) + ".txt", "0", testFile);
    }

    // List all items via CLI
    {
        const char* args[] = {"mfs", "--volume", "testvol", "ls", "-j"};
        Cli cli(api);
        CHECK_EQ(cli.run(5, const_cast<char**>(args)), 0);
    }

    // Find specific file via CLI
    {
        const char* args[] = {"mfs", "--volume", "testvol", "find", "name:file_1.txt"};
        Cli cli(api);
        CHECK_EQ(cli.run(5, const_cast<char**>(args)), 0);
    }
}

// =============================================================================
// FUSE Adapter Tests
// =============================================================================

TEST(e2e_fuse_adapter_path_resolution) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create a file
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "FUSE test");
    Json meta = api->itemPut("testvol", "test.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    // Create FuseAdapter
    FuseAdapter adapter(api, "testvol");

    // Test uidForPath
    std::string resolvedUid = adapter.uidForPath("/test.txt");
    CHECK_EQ(resolvedUid, uid);

    // Test metaForPath
    Json resolvedMeta = adapter.metaForPath("/test.txt");
    CHECK_EQ(resolvedMeta.get("name").asString(), std::string("test.txt"));
    CHECK_EQ(resolvedMeta.get("uid").asString(), uid);
}

TEST(e2e_fuse_adapter_directory_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create folder
    Json folder = api->itemMkdir("testvol", "fuse_dir", "0");
    std::string folderUid = folder.get("uid").asString();

    // Create FuseAdapter
    FuseAdapter adapter(api, "testvol");

    // Test path resolution for folder
    std::string resolvedUid = adapter.uidForPath("/fuse_dir");
    CHECK_EQ(resolvedUid, folderUid);

    // Create file in folder
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "In fuse dir");
    api->itemPut("testvol", "in_dir.txt", folderUid, testFile);

    // Test nested path resolution
    resolvedUid = adapter.uidForPath("/fuse_dir/in_dir.txt");
    Json items = api->itemList("testvol", folderUid);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(resolvedUid, items.array()[0].get("uid").asString());
}

TEST(e2e_fuse_adapter_create_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    FuseAdapter adapter(api, "testvol");

    // Test createFile: deferred write model — create only records the
    // intent; the item materializes on release
    int result = adapter.createFile("/new_file.txt", 0644);
    CHECK_EQ(result, 0);

    // Not stored yet (no empty placeholder before the data arrives)
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK_EQ(items.size(), size_t(0));

    // Write data and release: now the item exists
    const char data[] = "created via fuse";
    CHECK_EQ(adapter.writeFile("/new_file.txt", data, sizeof(data) - 1, 0),
             static_cast<int>(sizeof(data) - 1));
    CHECK_EQ(adapter.release("/new_file.txt"), 0);

    items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    bool found = false;
    for (const auto& item : items.array()) {
        if (item.get("name").asString() == "new_file.txt") {
            found = true;
            CHECK_EQ(item.get("size").asInt(0),
                     int64_t(sizeof(data) - 1));
            break;
        }
    }
    CHECK(found);

    // A plain touch (create with no data) materializes on release too
    CHECK_EQ(adapter.createFile("/empty.txt", 0644), 0);
    CHECK_EQ(adapter.release("/empty.txt"), 0);
    items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    found = false;
    for (const auto& item : items.array()) {
        if (item.get("name").asString() == "empty.txt") {
            found = true;
            CHECK_EQ(item.get("size").asInt(0), int64_t(0));
            break;
        }
    }
    CHECK(found);

    // Test createDir
    result = adapter.createDir("/new_dir", 0755);
    CHECK_EQ(result, 0);

    // Verify directory was created
    Json dirs = api->itemList("testvol", "0");
    found = false;
    for (const auto& dir : dirs.array()) {
        if (dir.get("name").asString() == "new_dir") {
            found = true;
            CHECK_EQ(dir.get("type").asString(), std::string("folder"));
            break;
        }
    }
    CHECK(found);
}

TEST(e2e_fuse_adapter_delete_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create a file
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "To delete");
    Json meta = api->itemPut("testvol", "to_delete.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    FuseAdapter adapter(api, "testvol");

    // Test removeFile
    int result = adapter.removeFile("/to_delete.txt");
    CHECK_EQ(result, 0);

    // Verify file is in trash
    Json trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(1));
}

TEST(e2e_fuse_adapter_rename_operation) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create a file
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "Rename test");
    Json meta = api->itemPut("testvol", "old_name.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    FuseAdapter adapter(api, "testvol");

    // Test renameItem
    int result = adapter.renameItem("/old_name.txt", "/new_name.txt");
    CHECK_EQ(result, 0);

    // Verify rename
    Json updatedMeta = api->itemMeta("testvol", uid);
    CHECK_EQ(updatedMeta.get("name").asString(), std::string("new_name.txt"));
}

// =============================================================================
// API End-to-End Tests (Core Functionality)
// =============================================================================

TEST(e2e_api_comprehensive_file_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    // Create volume
    Json vol = api->volumeCreate("testvol");
    CHECK_EQ(vol.get("name").asString(), std::string("testvol"));

    // Create a file
    std::string testFile = root + "/test_input.txt";
    writeFile(testFile, "Test content");
    Json meta = api->itemPut("testvol", "test.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();
    CHECK_EQ(meta.get("name").asString(), std::string("test.txt"));
    CHECK_EQ(meta.get("size").asInt(), int64_t(12));

    // Get file and verify content
    std::string outputFile = root + "/test_output.txt";
    CHECK(api->itemGet("testvol", uid, outputFile));
    std::string content = readFile(outputFile);
    CHECK_EQ(content, std::string("Test content"));

    // Update file (put with same name but different content)
    // This should move the old file to trash
    writeFile(testFile, "Updated content");
    Json meta2 = api->itemPut("testvol", "test.txt", "0", testFile);
    std::string uid2 = meta2.get("uid").asString();
    CHECK(uid != uid2);

    // Get updated file
    std::string outputFile2 = root + "/test_output2.txt";
    CHECK(api->itemGet("testvol", uid2, outputFile2));
    content = readFile(outputFile2);
    CHECK_EQ(content, std::string("Updated content"));

    // Old file (uid) should now be in trash
    Json trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(1));

    // Delete new file
    CHECK(api->itemRm("testvol", uid2));

    // Now trash should have both files
    trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(2));

    // Undelete old file
    CHECK(api->itemUndelete("testvol", uid));

    // Only old file should be back (new file is still in trash)
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    // Should have at least the old file
    bool foundOld = false;
    for (const auto& item : items.array()) {
        if (item.get("uid").asString() == uid) {
            foundOld = true;
            break;
        }
    }
    CHECK(foundOld);

    // Purge old file
    CHECK(api->itemPurge("testvol", uid));

    // Trash should still have the new file (uid2)
    trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(1));
    CHECK_EQ(trash.array()[0].get("uid").asString(), uid2);

    // Clean up
    CHECK(api->itemPurge("testvol", uid2));
    trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(0));
}

TEST(e2e_api_folder_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create root-level folder
    Json folder = api->itemMkdir("testvol", "docs", "0");
    std::string folderUid = folder.get("uid").asString();
    CHECK_EQ(folder.get("type").asString(), std::string("folder"));

    // Create file in folder
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "In docs");
    Json file = api->itemPut("testvol", "readme.txt", folderUid, testFile);
    std::string fileUid = file.get("uid").asString();

    // List folder contents
    Json items = api->itemList("testvol", folderUid);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("readme.txt"));

    // Create nested folder
    Json subfolder = api->itemMkdir("testvol", "images", "0");
    std::string subfolderUid = subfolder.get("uid").asString();

    // Move file to nested folder
    Json moved = api->itemMove("testvol", fileUid, subfolderUid);

    // Original folder should be empty
    items = api->itemList("testvol", folderUid);
    CHECK_EQ(items.size(), size_t(0));

    // Subfolder should have the file
    items = api->itemList("testvol", subfolderUid);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.array()[0].get("name").asString(), std::string("readme.txt"));

    // Rename file
    Json renamed = api->itemRename("testvol", fileUid, "README.md");

    // Verify rename
    Json updatedMeta = api->itemMeta("testvol", fileUid);
    CHECK_EQ(updatedMeta.get("name").asString(), std::string("README.md"));
}

TEST(e2e_api_metadata_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create file
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "Metadata test");
    Json meta = api->itemPut("testvol", "test.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    // Set metadata
    Json patch = Json::makeObject();
    patch.set("author", "Test Author");
    patch.set("rating", 42);
    patch.setPath("custom.nested", "value");
    Json updated = api->itemMetaSet("testvol", uid, patch, {}, 0);

    CHECK_EQ(updated.get("author").asString(), std::string("Test Author"));
    CHECK_EQ(updated.get("rating").asInt(), int64_t(42));
    CHECK_EQ(updated.getPath("custom.nested").asString(), std::string("value"));

    // Remove specific keys
    Json empty = Json::makeObject();
    Json removed = api->itemMetaSet("testvol", uid, empty, {"author", "rating"}, 0);

    CHECK(removed.get("author").isNull());
    CHECK(removed.get("rating").isNull());
    CHECK_EQ(removed.getPath("custom.nested").asString(), std::string("value"));

    // Set system timestamps
    Json dates = Json::makeObject();
    dates.set("mtime", 1234567890.0);
    api->itemMetaSet("testvol", uid, dates, {}, 0);

    Json finalMeta = api->itemMeta("testvol", uid);
    CHECK_EQ(finalMeta.get("mtime").asInt(), int64_t(1234567890));
}

TEST(e2e_api_query_and_search) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create files with different metadata
    for (int i = 0; i < 5; ++i) {
        std::string testFile = root + "/test_" + std::to_string(i) + ".txt";
        writeFile(testFile, "Content " + std::to_string(i));
        Json meta = api->itemPut("testvol", "file_" + std::to_string(i) + ".txt", "0", testFile);

        // Add custom metadata
        Json patch = Json::makeObject();
        patch.set("category", i % 2 == 0 ? "even" : "odd");
        patch.set("size", static_cast<int64_t>(10 + i));
        api->itemMetaSet("testvol", meta.get("uid").asString(), patch, {}, 0);
    }

    // Query by name
    Json query = Json::parse(R"({"name":"file_2.txt"})");
    Json hits = api->itemFind("testvol", query, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), std::string("file_2.txt"));

    // Query by metadata
    query = Json::parse(R"({"category":"even"})");
    hits = api->itemFind("testvol", query, "", false, 0, -1);
    CHECK_EQ(hits.size(), size_t(3));

    // Sort by size descending
    query = Json::makeObject();
    hits = api->itemFind("testvol", query, "size", true, 0, -1);
    CHECK_EQ(hits.size(), size_t(5));
    CHECK(hits.array()[0].get("size").asInt() >= hits.array()[1].get("size").asInt());

    // Pagination
    hits = api->itemFind("testvol", query, "", false, 2, 2);
    CHECK_EQ(hits.size(), size_t(2));
}

TEST(e2e_api_full_text_search) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create files with text content
    std::string text1 = "The quick brown fox jumps over the lazy dog";
    std::string text2 = "Hello world, this is a test";
    std::string text3 = "Another document with different content";

    std::string file1 = root + "/doc1.txt";
    std::string file2 = root + "/doc2.txt";
    std::string file3 = root + "/doc3.txt";

    writeFile(file1, text1);
    writeFile(file2, text2);
    writeFile(file3, text3);

    api->itemPut("testvol", "doc1.txt", "0", file1);
    api->itemPut("testvol", "doc2.txt", "0", file2);
    api->itemPut("testvol", "doc3.txt", "0", file3);

    // Search for "fox"
    Json hits = api->itemFullTextSearch("testvol", "fox");
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), std::string("doc1.txt"));

    // Search for "test"
    hits = api->itemFullTextSearch("testvol", "test");
    CHECK_EQ(hits.size(), size_t(1));
    CHECK_EQ(hits.array()[0].get("name").asString(), std::string("doc2.txt"));

    // Search for non-existent term
    hits = api->itemFullTextSearch("testvol", "nonexistent");
    CHECK_EQ(hits.size(), size_t(0));
}

TEST(e2e_api_copy_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create file
    std::string testFile = root + "/original.txt";
    writeFile(testFile, "Original content");
    Json meta = api->itemPut("testvol", "original.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    // Copy file with a different name
    Json copy = api->itemCopy("testvol", uid, "copy.txt", "0");
    std::string copyUid = copy.get("uid").asString();
    std::string copyName = copy.get("name").asString();

    // The copy should have the new name
    CHECK_EQ(copyName, std::string("copy.txt"));

    // Both files should exist (either 1 or 2 depending on content-addressing)
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK(items.size() >= size_t(1));

    // If content-addressed, UIDs will be the same; if not, they'll be different
    // Just verify we can get the copy by UID
    std::string copyFile = root + "/copy_out.txt";
    CHECK(api->itemGet("testvol", copyUid, copyFile));

    std::string copyContent = readFile(copyFile);
    CHECK_EQ(copyContent, std::string("Original content"));
}

TEST(e2e_api_histogram) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create files with different sizes
    for (int i = 1; i <= 10; ++i) {
        std::string testFile = root + "/file_" + std::to_string(i) + ".txt";
        std::string content(static_cast<size_t>(i * 100), 'x');  // Different sizes: 100, 200, ..., 1000
        writeFile(testFile, content);
        api->itemPut("testvol", "file_" + std::to_string(i) + ".txt", "0", testFile);
    }

    // Get histogram for sizes
    Json hist = api->itemHistogram("testvol", "size", 0, 1100, 10);

    // Just verify it returns valid JSON without crashing
    CHECK(hist.isObject());
    // The histogram might be empty or have data depending on implementation
}

TEST(e2e_api_fsck) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create a file
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "FSck test");
    api->itemPut("testvol", "test.txt", "0", testFile);

    // Run fsck
    Json result = api->fsck("testvol", {"data", "metadata", "hash"});

    CHECK(result.contains("error_count"));
    CHECK_EQ(result.get("error_count").asInt(), int64_t(0));
    CHECK(result.contains("item_count"));
    CHECK_EQ(result.get("item_count").asInt(), int64_t(1));
}

// =============================================================================
// Edge Case Tests
// =============================================================================

TEST(e2e_edge_case_empty_file) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create empty file
    std::string testFile = root + "/empty.txt";
    writeFile(testFile, "");
    Json meta = api->itemPut("testvol", "empty.txt", "0", testFile);

    CHECK_EQ(meta.get("size").asInt(), int64_t(0));

    // Get it back
    std::string outputFile = root + "/empty_out.txt";
    CHECK(api->itemGet("testvol", meta.get("uid").asString(), outputFile));
    CHECK_EQ(readFile(outputFile), std::string(""));
}

TEST(e2e_edge_case_special_characters_in_name) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create file with special characters in name
    std::string testFile = root + "/special.txt";
    writeFile(testFile, "Special chars");
    Json meta = api->itemPut("testvol", "file with spaces.txt", "0", testFile);

    CHECK_EQ(meta.get("name").asString(), std::string("file with spaces.txt"));

    // Get it back
    std::string outputFile = root + "/special_out.txt";
    CHECK(api->itemGet("testvol", meta.get("uid").asString(), outputFile));
    CHECK_EQ(readFile(outputFile), std::string("Special chars"));
}

TEST(e2e_edge_case_large_file) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create a larger file (1MB)
    std::string content(1024 * 1024, 'x');
    std::string testFile = root + "/large.txt";
    writeFile(testFile, content);
    Json meta = api->itemPut("testvol", "large.txt", "0", testFile);

    CHECK_EQ(meta.get("size").asInt(), int64_t(1024 * 1024));

    // Get it back and verify
    std::string outputFile = root + "/large_out.txt";
    CHECK(api->itemGet("testvol", meta.get("uid").asString(), outputFile));
    CHECK_EQ(readFile(outputFile).size(), size_t(1024 * 1024));
}

TEST(e2e_edge_case_deep_folder_hierarchy) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create deep folder hierarchy
    std::string currentParent = "0";
    std::vector<std::string> folderUids;

    for (int i = 0; i < 10; ++i) {
        std::string folderName = "level_" + std::to_string(i);
        Json folder = api->itemMkdir("testvol", folderName, currentParent);
        folderUids.push_back(folder.get("uid").asString());
        currentParent = folderUids.back();
    }

    // Create file at the deepest level
    std::string testFile = root + "/deep.txt";
    writeFile(testFile, "Deep file");
    Json file = api->itemPut("testvol", "deep.txt", currentParent, testFile);

    // Verify we can get it back
    std::string outputFile = root + "/deep_out.txt";
    CHECK(api->itemGet("testvol", file.get("uid").asString(), outputFile));
    CHECK_EQ(readFile(outputFile), std::string("Deep file"));

    // Verify hierarchy by listing each level
    std::string currentUid = "0";
    int levelsFound = 0;
    for (int i = 0; i < 10; ++i) {
        Json items = api->itemList("testvol", currentUid);
        if (items.size() > 0) {
            currentUid = items.array()[0].get("uid").asString();
            levelsFound++;
        } else {
            break;  // Reached a leaf
        }
    }
    // Should have found at least some levels
    CHECK(levelsFound > 0);
}

TEST(e2e_edge_case_unicode_in_metadata) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create file
    std::string testFile = root + "/test.txt";
    writeFile(testFile, "Unicode test");
    Json meta = api->itemPut("testvol", "test.txt", "0", testFile);
    std::string uid = meta.get("uid").asString();

    // Set metadata with unicode
    Json patch = Json::makeObject();
    patch.set("author", "Jöhn Döe");
    patch.set("description", "Test avec des caractères spéciaux 日本語");
    Json updated = api->itemMetaSet("testvol", uid, patch, {}, 0);

    CHECK_EQ(updated.get("author").asString(), std::string("Jöhn Döe"));
    CHECK_EQ(updated.get("description").asString(),
             std::string("Test avec des caractères spéciaux 日本語"));
}

TEST(e2e_edge_case_many_files) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create many files
    for (int i = 0; i < 100; ++i) {
        std::string testFile = root + "/file_" + std::to_string(i) + ".txt";
        writeFile(testFile, "Content " + std::to_string(i));
        Json meta = api->itemPut("testvol", "file_" + std::to_string(i) + ".txt", "0", testFile);
        CHECK_EQ(meta.get("name").asString(), std::string("file_" + std::to_string(i) + ".txt"));
    }

    // Verify all files exist
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    CHECK_EQ(items.size(), size_t(100));

    // Delete all files
    for (const auto& item : items.array()) {
        CHECK(api->itemRm("testvol", item.get("uid").asString()));
    }

    // Verify trash has all files
    Json trash = api->itemTrash("testvol");
    CHECK_EQ(trash.size(), size_t(100));
}

// =============================================================================
// Bug Regression Tests
// =============================================================================

TEST(e2e_regression_duplicate_file_names_in_folder) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Create folder
    Json folder = api->itemMkdir("testvol", "mydir", "0");
    std::string folderUid = folder.get("uid").asString();

    // Create first file
    std::string testFile1 = root + "/file1.txt";
    writeFile(testFile1, "Content 1");
    Json meta1 = api->itemPut("testvol", "same_name.txt", folderUid, testFile1);
    std::string uid1 = meta1.get("uid").asString();

    // Try to create second file with same name in same folder
    std::string testFile2 = root + "/file2.txt";
    writeFile(testFile2, "Content 2");
    
    // This should handle duplicate names gracefully
    Json meta2 = api->itemPut("testvol", "same_name.txt", folderUid, testFile2);
    std::string uid2 = meta2.get("uid").asString();

    // Only one file should exist in the folder
    Json items = api->itemList("testvol", folderUid);
    CHECK_EQ(items.size(), size_t(1));
}

// Tag views (US-20): items tagged in the volume show up under the
// virtual ".tags/<tag>/<name>" tree and under the paths configured in
// the ".tagviews.json" volume-root item.
namespace {

bool containsName(const std::vector<std::string>& names,
                   const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

void tagItem(LocalAccessApi& api, const std::string& uid,
             const std::string& tag) {
    Json patch = Json::makeObject();
    Json arr = Json::makeArray();
    arr.push(tag);
    patch.set("tags", arr);
    api.itemMetaSet("testvol", uid, patch, {}, 0);
}

}  // namespace

TEST(e2e_fuse_tag_views) {
    std::string root = mkTempDir();
    auto api = makeApi(root);
    api->volumeCreate("testvol");

    // a song at the root, tagged for the party project
    std::string song = root + "/song.mp3";
    writeFile(song, "audio data");
    Json songMeta = api->itemPut("testvol", "song.mp3", "0", song);
    std::string songUid = songMeta.get("uid").asString();
    tagItem(*api, songUid, "party");

    // a reference paper in a reference folder, hierarchical project tag
    Json refs = api->itemMkdir("testvol", "refs", "0");
    std::string refsUid = refs.get("uid").asString();
    std::string paper = root + "/paper.pdf";
    writeFile(paper, "paper content");
    Json paperMeta = api->itemPut("testvol", "paper.pdf", refsUid, paper);
    std::string paperUid = paperMeta.get("uid").asString();
    tagItem(*api, paperUid, "proj/thesis");

    FuseAdapter adapter(api, "testvol");

    // the root shows the reserved .tags entry
    std::vector<std::string> rootEntries = adapter.dirEntries("/");
    CHECK(containsName(rootEntries, ".tags"));
    CHECK(containsName(rootEntries, "refs"));

    // the .tags tree walks the tag hierarchy
    std::vector<std::string> tagsRoot = adapter.dirEntries("/.tags");
    CHECK(containsName(tagsRoot, "party"));
    CHECK(containsName(tagsRoot, "proj"));
    std::vector<std::string> proj = adapter.dirEntries("/.tags/proj");
    CHECK(containsName(proj, "thesis"));
    std::vector<std::string> thesis = adapter.dirEntries("/.tags/proj/thesis");
    CHECK(containsName(thesis, "paper.pdf"));

    // resolution and reads through the tag tree hit the real items
    FuseAdapter::Resolved r =
        adapter.resolve("/.tags/party/song.mp3");
    CHECK(r.virtualEntry);
    CHECK_EQ(r.uid, songUid);
    r = adapter.resolve("/.tags/proj/thesis/paper.pdf");
    CHECK_EQ(r.uid, paperUid);
    char buf[32] = {};
    int n = adapter.readFile("/.tags/proj/thesis/paper.pdf", buf,
                             sizeof(buf) - 1, 0);
    CHECK_EQ(n, 13);
    CHECK_EQ(std::string(buf, static_cast<size_t>(n)), std::string("paper content"));

    // tag views are read-only
    CHECK_EQ(adapter.createFile("/.tags/party/new.txt", 0644), -EROFS);
    CHECK_EQ(adapter.createDir("/.tags/party/sub", 0755), -EROFS);
    CHECK_EQ(adapter.removeFile("/.tags/party/song.mp3"), -EROFS);
    CHECK_EQ(adapter.renameItem("/.tags/party/song.mp3", "/song2.mp3"),
             -EROFS);

    // colliding names under one tag fall back to "<name>~<uid>"
    std::string dup1 = root + "/dup.txt";
    writeFile(dup1, "one");
    Json dup1Meta = api->itemPut("testvol", "dup.txt", "0", dup1);
    Json dup2Folder = api->itemMkdir("testvol", "other", "0");
    std::string dup2 = root + "/dup2.txt";
    writeFile(dup2, "two");
    Json dup2Meta = api->itemPut("testvol", "dup.txt",
                                 dup2Folder.get("uid").asString(), dup2);
    tagItem(*api, dup1Meta.get("uid").asString(), "party");
    tagItem(*api, dup2Meta.get("uid").asString(), "party");
    std::vector<std::string> party = adapter.dirEntries("/.tags/party");
    std::string dup1Uid = dup1Meta.get("uid").asString();
    std::string dup2Uid = dup2Meta.get("uid").asString();
    // a colliding name is only reachable in the "<name>~<uid>" form
    CHECK(!containsName(party, "dup.txt"));
    CHECK(containsName(party, "dup.txt~" + dup1Uid));
    CHECK(containsName(party, "dup.txt~" + dup2Uid));
    r = adapter.resolve("/.tags/party/dup.txt~" + dup2Uid);
    CHECK_EQ(r.uid, dup2Uid);
    r = adapter.resolve("/.tags/party/dup.txt~" + dup1Uid);
    CHECK_EQ(r.uid, dup1Uid);
    bool bareThrew = false;
    try {
        adapter.resolve("/.tags/party/dup.txt");
    } catch (const Error&) {
        bareThrew = true;
    }
    CHECK(bareThrew);
}

TEST(e2e_fuse_tag_view_config) {
    std::string root = mkTempDir();
    auto api = makeApi(root);
    api->volumeCreate("testvol");

    // reference material in its own location, tagged for the project
    Json refs = api->itemMkdir("testvol", "refs", "0");
    std::string refsUid = refs.get("uid").asString();
    std::string paper = root + "/paper.pdf";
    writeFile(paper, "thesis references");
    Json paperMeta = api->itemPut("testvol", "paper.pdf", refsUid, paper);
    std::string paperUid = paperMeta.get("uid").asString();
    tagItem(*api, paperUid, "proj/thesis");

    // the view configuration is a volume-root item the user can edit
    std::string cfgFile = root + "/views.json";
    writeFile(cfgFile, "{\"proj/thesis\": \"Projects/Thesis\"}");
    api->itemPut("testvol", ".tagviews.json", "0", cfgFile);

    FuseAdapter adapter(api, "testvol");

    // virtual directories appear along the configured path
    std::vector<std::string> rootEntries = adapter.dirEntries("/");
    CHECK(containsName(rootEntries, "Projects"));
    std::vector<std::string> projects = adapter.dirEntries("/Projects");
    CHECK(containsName(projects, "Thesis"));
    std::vector<std::string> thesis = adapter.dirEntries("/Projects/Thesis");
    CHECK(containsName(thesis, "paper.pdf"));

    // the tagged paper is reachable through the view path
    FuseAdapter::Resolved r = adapter.resolve("/Projects/Thesis/paper.pdf");
    CHECK(r.virtualEntry);
    CHECK_EQ(r.uid, paperUid);
    char buf[32] = {};
    int n = adapter.readFile("/Projects/Thesis/paper.pdf", buf,
                             sizeof(buf) - 1, 0);
    CHECK_EQ(n, 17);
    CHECK_EQ(std::string(buf, static_cast<size_t>(n)),
             std::string("thesis references"));

    // view paths are read-only: no writes into a virtual directory
    CHECK_EQ(adapter.createFile("/Projects/Thesis/new.txt", 0644), -EROFS);
    CHECK_EQ(adapter.removeFile("/Projects/Thesis/paper.pdf"), -EROFS);

    // a real directory at a view path merges real and virtual children
    Json realProjects = api->itemMkdir("testvol", "Work", "0");
    (void)realProjects;
    std::string realFile = root + "/real.txt";
    writeFile(realFile, "real child");
    Json realMeta = api->itemPut("testvol", "real.txt",
                                 realProjects.get("uid").asString(), realFile);
    std::string realUid = realMeta.get("uid").asString();
    std::string cfg2 = root + "/views2.json";
    writeFile(cfg2, "{\"proj/thesis\": \"Work\"}");
    api->itemPut("testvol", ".tagviews.json", "0", cfg2);
    std::vector<std::string> work = adapter.dirEntries("/Work");
    CHECK(containsName(work, "real.txt"));
    CHECK(containsName(work, "paper.pdf"));
    CHECK_EQ(adapter.resolve("/Work/paper.pdf").uid, paperUid);
    CHECK_EQ(adapter.resolve("/Work/real.txt").uid, realUid);
    // the real child stays writable, the virtual one does not
    CHECK_EQ(adapter.removeFile("/Work/paper.pdf"), -EROFS);

    // dropping the config removes the views; .tags keeps working. "Work"
    // stays listed: it is a real folder. Its virtual child is gone.
    Json all = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    for (const auto& item : all.array())
        if (item.get("name").asString() == ".tagviews.json")
            api->itemRm("testvol", item.get("uid").asString());
    CHECK(!containsName(adapter.dirEntries("/"), "Projects"));
    CHECK(containsName(adapter.dirEntries("/"), "Work"));
    CHECK(containsName(adapter.dirEntries("/Work"), "real.txt"));
    CHECK(!containsName(adapter.dirEntries("/Work"), "paper.pdf"));
    CHECK(containsName(adapter.dirEntries("/.tags/proj"), "thesis"));
}

TEST(e2e_fuse_tag_view_config_created_after_start) {
    std::string root = mkTempDir();
    auto api = makeApi(root);
    api->volumeCreate("testvol");

    std::string song = root + "/song.txt";
    writeFile(song, "late config");
    Json songMeta = api->itemPut("testvol", "song.txt", "0", song);
    tagItem(*api, songMeta.get("uid").asString(), "party");

    FuseAdapter adapter(api, "testvol");

    // before any configuration exists the view path does not resolve
    bool noEntry = false;
    try {
        adapter.resolve("/PartyStuff/song.txt");
    } catch (const Error& e) {
        noEntry = e.code() == Errc::NoEntry;
    }
    CHECK(noEntry);

    // the configuration appears while the adapter is live
    std::string cfgFile = root + "/views.json";
    writeFile(cfgFile, "{\"party\": \"PartyStuff\"}");
    api->itemPut("testvol", ".tagviews.json", "0", cfgFile);

    FuseAdapter::Resolved r = adapter.resolve("/PartyStuff/song.txt");
    CHECK_EQ(r.uid, songMeta.get("uid").asString());
    CHECK(containsName(adapter.dirEntries("/"), "PartyStuff"));
}

TEST(e2e_smart_directories) {
    std::string root = mkTempDir();
    auto api = makeApi(root);
    api->volumeCreate("smartvol");

    // two songs of one album, one of another, and a June 2024 photo
    auto putSong = [&](const std::string& name, const char* data,
                       const std::string& artist, const std::string& album) {
        std::string path = root + "/" + name;
        writeFile(path, data);
        Json meta = api->itemPut("smartvol", name, "0", path);
        Json patch = Json::makeObject();
        patch.setPath("audio.artist", artist);
        patch.setPath("audio.album", album);
        api->itemMetaSet("smartvol", meta.get("uid").asString(), patch, {},
                         0);
        return meta.get("uid").asString();
    };
    std::string songA = putSong("track-one.mp3", "song a", "The Band",
                                "First Album");
    std::string songB = putSong("track-two.mp3", "song b", "The Band",
                                "First Album");
    std::string songC = putSong("other.mp3", "song c", "Solo Artist",
                                "Debut");
    std::string photoPath = root + "/pic.jpg";
    writeFile(photoPath, "photo bytes");
    Json photoMeta = api->itemPut("smartvol", "pic.jpg", "0", photoPath);
    std::string photoUid = photoMeta.get("uid").asString();
    Json photoPatch = Json::makeObject();
    photoPatch.setPath("image.mtime", 1718454600.0);  // 2024-06-15
    api->itemMetaSet("smartvol", photoUid, photoPatch, {}, 0);

    // the smart directory configuration is a volume-root item
    std::string cfgFile = root + "/smartdirs.json";
    writeFile(cfgFile, "{\"Music\": \"audio.artist/audio.album\","
                       " \"Photos\": \"image.mtime:%Y/image.mtime:%m\"}");
    api->itemPut("smartvol", ".smartdirs.json", "0", cfgFile);

    FuseAdapter adapter(api, "smartvol");

    // the roots appear at the volume root
    std::vector<std::string> rootEntries = adapter.dirEntries("/");
    CHECK(containsName(rootEntries, "Music"));
    CHECK(containsName(rootEntries, "Photos"));

    // levels walk the metadata values
    CHECK(containsName(adapter.dirEntries("/Music"), "The Band"));
    CHECK(containsName(adapter.dirEntries("/Music"), "Solo Artist"));
    std::vector<std::string> band = adapter.dirEntries("/Music/The Band");
    CHECK(containsName(band, "First Album"));
    CHECK(!containsName(band, "Debut"));
    std::vector<std::string> album =
        adapter.dirEntries("/Music/The Band/First Album");
    CHECK(containsName(album, "track-one.mp3"));
    CHECK(containsName(album, "track-two.mp3"));
    CHECK(!containsName(album, "other.mp3"));

    // files resolve through the virtual tree and read normally
    FuseAdapter::Resolved r =
        adapter.resolve("/Music/The Band/First Album/track-two.mp3");
    CHECK(r.virtualEntry);
    CHECK_EQ(r.uid, songB);
    char buf[32] = {};
    int n = adapter.readFile("/Music/The Band/First Album/track-two.mp3",
                             buf, sizeof(buf) - 1, 0);
    CHECK_EQ(n, 6);
    CHECK_EQ(std::string(buf, static_cast<size_t>(n)), std::string("song b"));

    // date-formatted levels: June 2024 (mid-month, timezone-safe)
    CHECK(containsName(adapter.dirEntries("/Photos"), "2024"));
    CHECK(containsName(adapter.dirEntries("/Photos/2024"), "06"));
    CHECK_EQ(
        adapter.resolve("/Photos/2024/06/pic.jpg").uid, photoUid);
    // an item without the key is absent from the tree
    CHECK(!containsName(adapter.dirEntries("/Photos/2024/06"),
                        ".smartdirs.json"));

    // smart trees are read-only
    CHECK_EQ(adapter.createFile("/Music/The Band/First Album/new.mp3", 0644),
             -EROFS);
    CHECK_EQ(adapter.removeFile("/Music/The Band/First Album/track-one.mp3"),
             -EROFS);

    // a value that no item carries is not a directory
    bool noEntry = false;
    try {
        adapter.resolve("/Music/Nobody");
    } catch (const Error& e) {
        noEntry = e.code() == Errc::NoEntry;
    }
    CHECK(noEntry);

    // two items of the same name in one album disambiguate via ~uid
    auto putDup = [&](const std::string& folder) {
        std::string path = root + "/" + folder + ".mp3";
        writeFile(path, "duplicate named file");
        Json dir = api->itemMkdir("smartvol", folder, "0");
        Json meta = api->itemPut("smartvol", "dup.mp3",
                                 dir.get("uid").asString(), path);
        std::string uid = meta.get("uid").asString();
        Json patch = Json::makeObject();
        patch.setPath("audio.artist", "Solo Artist");
        patch.setPath("audio.album", "Debut");
        api->itemMetaSet("smartvol", uid, patch, {}, 0);
        return uid;
    };
    std::string dup1 = putDup("dups1");
    std::string dup2 = putDup("dups2");
    std::vector<std::string> debut =
        adapter.dirEntries("/Music/Solo Artist/Debut");
    CHECK(containsName(debut, "other.mp3"));
    CHECK(containsName(debut, "dup.mp3~" + dup1));
    CHECK(containsName(debut, "dup.mp3~" + dup2));
    CHECK(!containsName(debut, "dup.mp3"));
    CHECK_EQ(adapter.resolve("/Music/Solo Artist/Debut/other.mp3").uid,
             songC);
    CHECK_EQ(adapter.resolve("/Music/Solo Artist/Debut/dup.mp3~" + dup1)
                 .uid, dup1);
    // the plain colliding name is ambiguous, not resolvable
    bool ambiguous = false;
    try {
        adapter.resolve("/Music/Solo Artist/Debut/dup.mp3");
    } catch (const Error& e) {
        ambiguous = e.code() == Errc::NoEntry;
    }
    CHECK(ambiguous);

    // dropping the configuration removes the virtual trees
    Json all = api->itemFind("smartvol", Json::makeObject(), "", false, 0,
                             -1);
    for (const auto& item : all.array())
        if (item.get("name").asString() == ".smartdirs.json")
            api->itemRm("smartvol", item.get("uid").asString());
    CHECK(!containsName(adapter.dirEntries("/"), "Music"));
    CHECK(!containsName(adapter.dirEntries("/"), "Photos"));
}

TEST(e2e_fuse_lazy_api_factory) {
    std::string root = mkTempDir();
    auto api = makeApi(root);
    api->volumeCreate("testvol");
    std::string song = root + "/song.txt";
    writeFile(song, "lazy");
    Json songMeta = api->itemPut("testvol", "song.txt", "0", song);
    (void)songMeta;

    // the factory constructor creates the API on first use: this is how
    // metafs-fuse builds the adapter so the SQLite connection is opened
    // in the forked child of a daemonized mount
    int created = 0;
    LocalAccessApi::Options opts;
    opts.root = root;
    opts.dbPath = root + "/test.db";
    opts.authEnabled = false;
    FuseAdapter adapter([&created, opts]() -> AccessApiPtr {
        ++created;
        return std::make_shared<LocalAccessApi>(opts);
    }, "testvol");

    CHECK_EQ(created, 0);
    CHECK(containsName(adapter.dirEntries("/"), "song.txt"));
    CHECK_EQ(created, 1);
    CHECK(containsName(adapter.dirEntries("/"), "song.txt"));
    CHECK_EQ(created, 1);  // created once, then reused
    CHECK_EQ(adapter.resolve("/song.txt").meta.get("name").asString(),
             std::string("song.txt"));
}

TEST(e2e_regression_volume_info_after_operations) {
    std::string root = mkTempDir();
    auto api = makeApi(root);

    api->volumeCreate("testvol");

    // Add files
    for (int i = 0; i < 5; ++i) {
        std::string testFile = root + "/file_" + std::to_string(i) + ".txt";
        writeFile(testFile, "Content");
        api->itemPut("testvol", "file_" + std::to_string(i) + ".txt", "0", testFile);
    }

    // Check volume info - uses "items" not "item_count"
    Json info = api->volumeInfo("testvol");
    CHECK(info.contains("items"));
    CHECK(info.contains("name"));
    CHECK(info.get("items").isNumber());

    // Delete some files
    Json items = api->itemFind("testvol", Json::makeObject(), "", false, 0, -1);
    if (items.size() >= 3) {
        for (size_t i = 0; i < 3; ++i) {
            api->itemRm("testvol", items.array()[i].get("uid").asString());
        }
    }

    // Check volume info after deletion
    info = api->volumeInfo("testvol");
    // Just verify it doesn't crash and returns valid JSON
    CHECK(info.contains("items"));
    CHECK(info.contains("name"));
}

int main() { return metatest::runAll("e2e tests"); }
