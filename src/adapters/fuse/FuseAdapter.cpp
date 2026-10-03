#include "adapters/fuse/FuseAdapter.hpp"

#include "core/entities/Errors.hpp"

#define FUSE_USE_VERSION 31
#include <fuse3/fuse.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace metafs {

namespace {

FuseAdapter* g_adapter = nullptr;

int fuse_getattr(const char* path, struct stat* st, struct fuse_file_info*) {
    auto* a = g_adapter;
    if (std::strcmp(path, "/") == 0) {
        std::memset(st, 0, sizeof(*st));
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
        // the mount root is the volume: its timestamps are the volume
        // ctime, and the owner is the serving user (not root/1970)
        time_t t = static_cast<time_t>(a->volumeCtime());
        if (t <= 0) t = ::time(nullptr);
        st->st_mtime = t;
        st->st_ctime = t;
        st->st_atime = t;
        st->st_uid = ::geteuid();
        st->st_gid = ::getegid();
        return 0;
    }
    // created but not yet written: an empty regular file
    std::lock_guard<std::recursive_mutex> lock(a->mtx);
    if (a->pendingFiles_.count(path) > 0) {
        std::memset(st, 0, sizeof(*st));
        st->st_mode = S_IFREG | 0644;
        st->st_nlink = 1;
        st->st_uid = ::geteuid();
        st->st_gid = ::getegid();
        return 0;
    }
    try {
        FuseAdapter::Resolved r = a->resolve(path);
        std::memset(st, 0, sizeof(*st));
        st->st_mode =
            r.isDir ? S_IFDIR | 0755 : S_IFREG | 0644;
        st->st_nlink = 1;
        st->st_size = r.isDir ? 0 : r.meta.get("size").asInt(0);
        st->st_mtime = static_cast<time_t>(r.meta.get("mtime").asNumber(0));
        st->st_ctime = static_cast<time_t>(r.meta.get("ctime").asNumber(0));
        st->st_atime = static_cast<time_t>(r.meta.get("atime").asNumber(0));
        st->st_uid = ::geteuid();
        st->st_gid = ::getegid();
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int fuse_readdir(const char* path, void* buf, fuse_fill_dir_t filler,
                 off_t, struct fuse_file_info*, enum fuse_readdir_flags) {
    auto* a = g_adapter;
    filler(buf, ".", nullptr, 0, FUSE_FILL_DIR_PLUS);
    filler(buf, "..", nullptr, 0, FUSE_FILL_DIR_PLUS);
    std::string dirPath = path;
    std::lock_guard<std::recursive_mutex> lock(a->mtx);
    try {
        // real children merged with virtual tag-view entries
        std::vector<std::string> names = a->dirEntries(dirPath);
        for (const auto& name : names)
            filler(buf, name.c_str(), nullptr, 0, FUSE_FILL_DIR_PLUS);
    } catch (const Error& e) {
        if (dirPath != "/") return e.posixCode();
    }
    // newly created files that are not materialized yet
    for (const auto& pend : a->pendingFiles_) {
        auto pos = pend.rfind('/');
        if (pos == std::string::npos) continue;
        std::string dir = pos == 0 ? "/" : pend.substr(0, pos);
        if (dir == dirPath)
            filler(buf, pend.substr(pos + 1).c_str(), nullptr, 0,
                   FUSE_FILL_DIR_PLUS);
    }
    return 0;
}

int fuse_mknod(const char* path, mode_t mode, dev_t) {
    return g_adapter->createFile(path, mode);
}

// O_CREAT opens come here instead of mknod+open (libfuse: create replaces
// mknod+open when implemented); the item is materialized on release
int fuse_create(const char* path, mode_t mode, struct fuse_file_info*) {
    return g_adapter->createFile(path, mode);
}

int fuse_mkdir(const char* path, mode_t mode) {
    int rc = g_adapter->createDir(path, mode);
    return rc;
}

int fuse_unlink(const char* path) {
    return g_adapter->removeFile(path);
}

int fuse_rmdir(const char* path) {
    return g_adapter->removeDir(path);
}

int fuse_open(const char* path, struct fuse_file_info* fi) {
    std::lock_guard<std::recursive_mutex> lock(g_adapter->mtx);
    fi->fh = 0;
    try {
        FuseAdapter::Resolved r = g_adapter->resolve(path);
        (void)r;
        // Read handles carry the item content so fuse_read is a plain
        // slice. Write-only opens skip the load.
        if (!r.uid.empty() && (fi->flags & O_ACCMODE) != O_WRONLY) {
            try {
                fi->fh = g_adapter->openHandle(r.uid);
            } catch (const Error& e) {
                return e.posixCode();
            }
        }
        return 0;
    } catch (const Error& e) {
        // A file created but not yet written exists as a pending path:
        // its item is created on release, when the data is flushed
        if (e.code() == Errc::NoEntry &&
            (g_adapter->pendingFiles_.count(path) > 0 ||
             (fi->flags & O_CREAT))) {
            return 0;
        }
        return e.posixCode();
    }
}

int fuse_read(const char* path, char* buf, size_t size, off_t off,
              struct fuse_file_info* fi) {
    if (fi && fi->fh)
        return g_adapter->readFileHandle(fi->fh, buf, size, off);
    return g_adapter->readFile(path, buf, size, off);
}

int fuse_write(const char* path, const char* buf, size_t size, off_t off,
               struct fuse_file_info*) {
    return g_adapter->writeFile(path, buf, size, off);
}

int fuse_truncate(const char* path, off_t size, struct fuse_file_info*) {
    (void)size;
    // simplified: rewrite path content as empty
    int rc = g_adapter->writeFile(path, "", 0, 0);
    return rc >= 0 ? 0 : rc;
}

int fuse_release(const char* path, struct fuse_file_info* fi) {
    if (fi) g_adapter->closeHandle(fi->fh);
    return g_adapter->release(path);
}

int fuse_rename(const char* from, const char* to, unsigned int) {
    return g_adapter->renameItem(from, to);
}

int fuse_utimens(const char* path, const struct timespec tv[2],
                 struct fuse_file_info*) {
    (void)path;
    (void)tv;
    return 0;
}

int fuse_statfs(const char*, struct statvfs* sv) {
    std::memset(sv, 0, sizeof(*sv));
    sv->f_bsize = 4096;
    sv->f_namemax = 255;
    return 0;
}

} // namespace

FuseAdapter::FuseAdapter(AccessApiPtr api, std::string vol)
    : volume(std::move(vol)), api_(std::move(api)), views_(volume) {}

FuseAdapter::FuseAdapter(std::function<AccessApiPtr()> factory,
                         std::string vol)
    : volume(std::move(vol)), apiFactory_(std::move(factory)),
      views_(volume) {}

AccessApiPtr& FuseAdapter::api() {
    // with the factory constructor the first call happens in the
    // forked child of a daemonized mount
    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (!api_ && apiFactory_) {
        api_ = apiFactory_();
        apiFactory_ = nullptr;
    }
    return api_;
}

std::string FuseAdapter::dirname(const std::string& path) {
    auto pos = path.rfind('/');
    if (pos == std::string::npos || pos == 0) return "/";
    return path.substr(0, pos);
}

std::string FuseAdapter::basename(const std::string& path) {
    auto pos = path.rfind('/');
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

std::string FuseAdapter::parentUidFor(const std::string& parentPath) {
    if (parentPath == "/" || parentPath.empty()) return "0";
    return uidForPath(parentPath);
}

std::string FuseAdapter::uidForPath(const std::string& path) {
    if (path == "/" || path.empty()) return "0";
    std::lock_guard<std::recursive_mutex> lock(mtx);
    auto cached = pathCache_.find(path);
    if (cached != pathCache_.end()) return cached->second;
    Json meta = metaForPath(path);
    std::string uid = meta.get("uid").asString("");
    if (!uid.empty()) pathCache_[path] = uid;
    return uid;
}

Json FuseAdapter::metaForPath(const std::string& path) {
    if (path == "/" || path.empty()) return Json::makeObject();
    std::string name = basename(path);
    std::string parent = parentUidFor(dirname(path));
    Json query = Json::makeObject();
    Json cond = Json::makeObject();
    cond.set("$eq", name);
    query.set("name", name);
    Json parentQuery = Json::makeObject();
    parentQuery.set("name", name);
    parentQuery.set("parent", parent);
    Json hits = api()->itemFind(volume, parentQuery, "", false, 0, -1);
    if (hits.isArray() && hits.size() > 0) return hits.array()[0];
    throw Error(Errc::NoEntry, "no such path: " + path);
}

// ---- tag views (US-20) ----

FuseAdapter::Resolved FuseAdapter::resolve(const std::string& path) {
    return views_.resolve(*api(), path);
}

double FuseAdapter::volumeCtime() {
    try {
        for (const auto& v : api()->volumesList().array())
            if (v.get("name").asString("") == volume)
                return v.get("ctime").asNumber(0);
    } catch (const Error&) {
    }
    return 0;
}

std::vector<std::string> FuseAdapter::dirEntries(const std::string& path) {
    return views_.dirEntries(*api(), path);
}

bool FuseAdapter::blockedForWrite(const std::string& path, bool creating) {
    return views_.blockedForWrite(*api(), path, creating);
}

int FuseAdapter::createFile(const std::string& path, mode_t) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (blockedForWrite(path, true)) return -EROFS;
    // Deferred creation: the item is materialized on release, together
    // with the written data (or empty for a plain touch). Creating it
    // here would leave an empty placeholder revision in the trash once
    // the real content is stored.
    try {
        metaForPath(path);  // already exists
        return -EEXIST;
    } catch (const Error& e) {
        if (e.code() != Errc::NoEntry) return e.posixCode();
    }
    pendingFiles_.insert(path);
    return 0;
}

int FuseAdapter::createDir(const std::string& path, mode_t) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (blockedForWrite(path, true)) return -EROFS;
    std::string name = basename(path);
    std::string parent = parentUidFor(dirname(path));
    try {
        api()->itemMkdir(volume, name, parent);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::readFile(const std::string& path, char* buf, size_t size,
                          off_t off) {
    try {
        Resolved r = resolve(path);
        if (r.uid.empty()) return -EISDIR;
        // Load into a call-local buffer and slice it: no shared temp
        // file for concurrent reader threads to clobber (the old
        // /tmp/metafs-read.<pid> dance returned EIO and wrong bytes
        // under concurrent reads).
        std::vector<uint8_t> content;
        api()->itemGetContent(volume, r.uid,
                              [&content](const uint8_t* p, int64_t n) {
                                  content.insert(content.end(), p, p + n);
                              });
        if (off < 0) return -EINVAL;
        if (static_cast<uint64_t>(off) >= content.size()) return 0;
        size_t n = content.size() - static_cast<size_t>(off);
        if (n > size) n = size;
        std::memcpy(buf, content.data() + off, n);
        return static_cast<int>(n);
    } catch (const Error& e) {
        return e.posixCode();
    }
}

uint64_t FuseAdapter::openHandle(const std::string& uid) {
    std::vector<uint8_t> content;
    api()->itemGetContent(volume, uid,
                          [&content](const uint8_t* p, int64_t n) {
                              content.insert(content.end(), p, p + n);
                          });
    std::lock_guard<std::recursive_mutex> lock(mtx);
    uint64_t h = nextHandle_++;
    readBuffers_[h] = std::move(content);
    return h;
}

int FuseAdapter::readFileHandle(uint64_t handle, char* buf, size_t size,
                                off_t off) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    auto it = readBuffers_.find(handle);
    if (it == readBuffers_.end()) return -EIO;
    const std::vector<uint8_t>& content = it->second;
    if (off < 0) return -EINVAL;
    if (static_cast<uint64_t>(off) >= content.size()) return 0;
    size_t n = content.size() - static_cast<size_t>(off);
    if (n > size) n = size;
    std::memcpy(buf, content.data() + off, n);
    return static_cast<int>(n);
}

void FuseAdapter::closeHandle(uint64_t handle) {
    if (handle == 0) return;
    std::lock_guard<std::recursive_mutex> lock(mtx);
    readBuffers_.erase(handle);
}

int FuseAdapter::writeFile(const std::string& path, const char* buf,
                           size_t size, off_t off) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    try {
        std::string uid = uidForPath(path);
        std::string& buffer = writeBuffers_[uid];
        if (off < 0) return -EINVAL;
        size_t pos = static_cast<size_t>(off);
        if (pos > buffer.size()) buffer.resize(pos);
        buffer.replace(pos, size, buf, size);
        if (pos + size > buffer.size()) buffer.resize(pos + size);
        return static_cast<int>(size);
    } catch (const Error& e) {
        // If file doesn't exist, use path as temporary key
        // The actual uid will be determined when the file is created
        if (e.code() == Errc::NoEntry) {
            // a path through the ".tags" tree or a virtual view entry
            // cannot accept writes
            if (blockedForWrite(path, true)) return -EROFS;
            std::string& buffer = writeBuffers_[path];
            if (off < 0) return -EINVAL;
            size_t pos = static_cast<size_t>(off);
            if (pos > buffer.size()) buffer.resize(pos);
            buffer.replace(pos, size, buf, size);
            if (pos + size > buffer.size()) buffer.resize(pos + size);
            return static_cast<int>(size);
        }
        return e.posixCode();
    }
}

int FuseAdapter::release(const std::string& path) {
    std::string p = path;
    auto pos = p.rfind('/');
    // basename: "/a" and "a" both name "a" (a leading slash must not end
    // up in the item name — it breaks lookups and readdir)
    std::string name =
        pos == std::string::npos ? p : p.substr(pos + 1);
    std::string dirPath =
        (pos == std::string::npos || pos == 0) ? "/" : p.substr(0, pos);
    auto parentOf = [this](const std::string& dp) -> std::string {
        return (dp == "/" || dp.empty()) ? "0" : uidForPath(dp);
    };
    std::lock_guard<std::recursive_mutex> lock(mtx);
    try {
        // write buffers are keyed by path (new file) or by uid (rewrite)
        auto it = writeBuffers_.find(p);
        bool byPath = it != writeBuffers_.end();
        if (!byPath) {
            std::string uid;
            try {
                uid = uidForPath(path);
            } catch (const Error&) {
            }
            if (!uid.empty()) it = writeBuffers_.find(uid);
        }
        bool stored = false;
        if (it != writeBuffers_.end()) {
            std::string parent = parentOf(dirPath);
            if (!byPath) {
                // rewrite of a materialized item: keep its name/parent
                Json meta = metaForPath(path);
                name = meta.get("name").asString();
                parent = meta.get("parent").asString("0");
            }
            api()->itemPutData(volume, name, parent, it->second.data(),
                             it->second.size());
            writeBuffers_.erase(it);
            stored = true;
        } else if (pendingFiles_.erase(p) > 0) {
            // no data was written: materialize the mknod'ed file (touch)
            api()->itemPutData(volume, name, parentOf(dirPath), "", 0);
            stored = true;
        }
        if (stored) {
            // the item exists now: not pending anymore, and the put may
            // have replaced the live revision, making the cached
            // path -> uid mapping stale
            pendingFiles_.erase(p);
            dropPathCache(p);
        }
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::removeFile(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    // created but never written: nothing to trash
    if (pendingFiles_.erase(path) > 0) {
        writeBuffers_.erase(path);
        return 0;
    }
    // removing through a tag view would remove the real item from an
    // unexpected place: virtual entries are read-only
    if (blockedForWrite(path, false)) return -EROFS;
    try {
        // resolve fresh: a revision replace (release) may have made the
        // cached path -> uid mapping stale
        dropPathCache(path);
        std::string uid = uidForPath(path);
        api()->itemRm(volume, uid);
        dropPathCache(path);
        // nothing may resurrect the item after unlink
        writeBuffers_.erase(uid);
        writeBuffers_.erase(path);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::removeDir(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    std::string prefix = path + "/";
    for (const auto& pend : pendingFiles_)
        if (pend.rfind(prefix, 0) == 0) return -ENOTEMPTY;
    if (blockedForWrite(path, false)) return -EROFS;
    try {
        std::string uid = uidForPath(path);
        api()->itemRm(volume, uid);
        dropPathCache(path);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::renameItem(const std::string& from, const std::string& to) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    // created but never written: just move the pending path
    if (pendingFiles_.count(from) > 0) {
        pendingFiles_.erase(from);
        pendingFiles_.insert(to);
        auto buf = writeBuffers_.find(from);
        if (buf != writeBuffers_.end()) {
            writeBuffers_[to] = buf->second;
            writeBuffers_.erase(buf);
        }
        return 0;
    }
    // renaming from or into a virtual entry would retag or relocate the
    // real item from an unexpected place: virtual entries are read-only
    if (blockedForWrite(from, false) || blockedForWrite(to, true))
        return -EROFS;
    try {
        // resolve the source fresh: a revision replace (release) may have
        // invalidated the cached mapping
        dropPathCache(from);
        std::string uid = uidForPath(from);
        std::string newName = basename(to);
        std::string newParent = parentUidFor(dirname(to));
        std::string oldParent = parentUidFor(dirname(from));
        if (oldParent != newParent) {
            api()->itemMove(volume, uid, newParent);
        }
        api()->itemRename(volume, uid, newName);
        // the old path is gone, and a moved folder takes its cached
        // children with it
        dropPathCache(from);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

void FuseAdapter::dropPathCache(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    pathCache_.erase(path);
    std::string prefix = path + "/";
    for (auto it = pathCache_.begin(); it != pathCache_.end();) {
        if (it->first.rfind(prefix, 0) == 0)
            it = pathCache_.erase(it);
        else
            ++it;
    }
}

int FuseAdapter::setattr(const std::string&, const struct timespec[]) {
    return 0;
}

void FuseAdapter::fillDir(void*, void (*)(void*, const char*, void*, off_t)) {}

int FuseAdapter::run(int argc, char* argv[]) {
    g_adapter = this;
    static struct fuse_operations ops{};
    ops.getattr = fuse_getattr;
    ops.readdir = fuse_readdir;
    ops.mknod = fuse_mknod;
    ops.create = fuse_create;
    ops.mkdir = fuse_mkdir;
    ops.unlink = fuse_unlink;
    ops.rmdir = fuse_rmdir;
    ops.open = fuse_open;
    ops.read = fuse_read;
    ops.write = fuse_write;
    ops.truncate = fuse_truncate;
    ops.release = fuse_release;
    ops.rename = fuse_rename;
    ops.utimens = fuse_utimens;
    ops.statfs = fuse_statfs;
    return fuse_main(argc, argv, &ops, nullptr);
}

} // namespace metafs
