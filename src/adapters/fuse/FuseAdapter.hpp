#pragma once

#include "accessapi/IAccessApi.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "accessapi/TagViews.hpp"

namespace metafs {

// FUSE3 adapter (milestone 3): maps filesystem operations to the Access API.
// The hierarchy (parent/name) is emulated on top of the item metadata as
// upstream does; all operations require the volume to exist.
//
// Tag views (US-20, see docs/plans/tag-views.md): every item is visible
// under ".tags/<tag>/<name>" (hierarchical tags nest), and items mapped in
// the ".tagviews.json" volume-root item ({"<tag>": "<path>"}) are visible
// under the configured path as well. Virtual entries are read-only.
class FuseAdapter {
public:
    FuseAdapter(AccessApiPtr api, std::string volume);
    // Lazy variant for daemonized mounts: libfuse daemonizes by
    // fork()ing inside fuse_main(), and a SQLite connection carried
    // across a fork is undefined (the child serves a stale WAL
    // snapshot forever). With this constructor the API is created on
    // first use, in the forked child. metafs-fuse uses this.
    explicit FuseAdapter(std::function<AccessApiPtr()> factory,
                        std::string volume);

    // Initializes the fuse operations struct; returns the fuse_main argv.
    int run(int argc, char* argv[]);

    std::string volume;

    // A resolved path: either a real item or a virtual tag-view entry.
    using Resolved = views::Resolved;

    // Path resolution helpers used by the FUSE callbacks.
    std::string uidForPath(const std::string& path);
    Json metaForPath(const std::string& path);
    // Full resolution: the ".tags" tree, then the real tree, then the
    // configured view paths. Throws Error(NoEntry) when nothing matches.
    Resolved resolve(const std::string& path);
    // Ctime of the mounted volume (0 when unknown): the FUSE root
    // getattr reports it as the mount directory's timestamps.
    double volumeCtime();
    // Names visible in a directory: real children merged with virtual
    // entries (".tags", tag sub-directories, view-mapped items).
    std::vector<std::string> dirEntries(const std::string& path);
    // True when a mutating operation must not touch this path: the
    // ".tags" tree and virtual view entries are read-only. With
    // creating=true a non-existing path is judged by its parent (only
    // real directories accept new items).
    bool blockedForWrite(const std::string& path, bool creating);
    int createFile(const std::string& path, mode_t mode);
    int createDir(const std::string& path, mode_t mode);
    int readFile(const std::string& path, char* buf, size_t size, off_t off);
    // Reads through an open handle: fuse_open loads the item content
    // once (same load-and-slice pattern as the web server's range
    // serving) and every read is a plain slice. This is what the FUSE
    // read callback uses; readFile(path, ...) re-loads per call and
    // exists for in-process users (tests).
    uint64_t openHandle(const std::string& uid);
    int readFileHandle(uint64_t handle, char* buf, size_t size, off_t off);
    void closeHandle(uint64_t handle);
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

    AccessApiPtr api_;
    std::function<AccessApiPtr()> apiFactory_;
    // The API, created on first use when constructed with a factory.
    AccessApiPtr& api();

    // shared view resolution (also used by the CLI and web)
    views::TagViews views_;

public:
    // uid -> open buffer for writes (simplified write model: full rewrite)
    std::map<std::string, std::string> writeBuffers_;
    // Files created with mknod but not yet materialized as items: the
    // item is created on release (with the written data, or empty for a
    // plain touch), so a first write does not leave an empty placeholder
    // revision behind in the trash.
    std::set<std::string> pendingFiles_;
    // Open read handles: content loaded at fuse_open, sliced at
    // fuse_read, freed at fuse_release. Guarded by mtx like the rest.
    std::map<uint64_t, std::vector<uint8_t>> readBuffers_;
    uint64_t nextHandle_ = 1;
    // libfuse serves requests from several worker threads: all mutable
    // adapter state below is guarded by this mutex. It is recursive
    // because the path helpers nest (uidForPath -> metaForPath ->
    // parentUidFor -> uidForPath).
    std::recursive_mutex mtx;

private:
};

} // namespace metafs
