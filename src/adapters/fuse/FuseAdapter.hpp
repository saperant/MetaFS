#pragma once

#include "accessapi/IAccessApi.hpp"

#include <map>
#include <mutex>
#include <set>
#include <string>

namespace metafs {

// FUSE3 adapter (milestone 3): maps filesystem operations to the Access API.
// The hierarchy (parent/name) is emulated on top of the item metadata as
// upstream does; all operations require the volume to exist.
class FuseAdapter {
public:
    FuseAdapter(AccessApiPtr api, std::string volume);

    // Initializes the fuse operations struct; returns the fuse_main argv.
    int run(int argc, char* argv[]);

    AccessApiPtr api;
    std::string volume;

    // Path resolution helpers used by the FUSE callbacks.
    std::string uidForPath(const std::string& path);
    Json metaForPath(const std::string& path);
    int createFile(const std::string& path, mode_t mode);
    int createDir(const std::string& path, mode_t mode);
    int readFile(const std::string& path, char* buf, size_t size, off_t off);
    int writeFile(const std::string& path, const char* buf, size_t size,
                  off_t off);
    // Flush the open write buffer (or the pending mknod/create) for path
    // and store the item: the deferred write model materializes items
    // here, not on create/write.
    int release(const std::string& path);
    int removeFile(const std::string& path);
    int removeDir(const std::string& path);
    int renameItem(const std::string& from, const std::string& to);
    int setattr(const std::string& path, const struct timespec tv[2]);
    void fillDir(void* buf, void (*fill)(void*, const char*, void*, off_t));
    // Drop the cached path -> uid mapping for path, and for everything
    // cached below it when path is a folder that moved.
    void dropPathCache(const std::string& path);

private:
    std::string dirname(const std::string& path);
    std::string basename(const std::string& path);
    std::string parentUidFor(const std::string& parentPath);
    // path -> uid cache (paths are stable within a mount)
    std::map<std::string, std::string> pathCache_;

public:
    // uid -> open buffer for writes (simplified write model: full rewrite)
    std::map<std::string, std::string> writeBuffers_;
    // Files created with mknod but not yet materialized as items: the
    // item is created on release (with the written data, or empty for a
    // plain touch), so a first write does not leave an empty placeholder
    // revision behind in the trash.
    std::set<std::string> pendingFiles_;
    // libfuse serves requests from several worker threads: all mutable
    // adapter state below is guarded by this mutex. It is recursive
    // because the path helpers nest (uidForPath -> metaForPath ->
    // parentUidFor -> uidForPath).
    std::recursive_mutex mtx;

private:
};

} // namespace metafs
