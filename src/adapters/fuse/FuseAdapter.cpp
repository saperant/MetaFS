#include "adapters/fuse/FuseAdapter.hpp"

#include "core/entities/Errors.hpp"

#define FUSE_USE_VERSION 31
#include <fuse3/fuse.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace metafs {

namespace {

FuseAdapter* g_adapter = nullptr;

int fuse_getattr(const char* path, struct stat* st, struct fuse_file_info*) {
    auto* a = g_adapter;
    if (std::strcmp(path, "/") == 0) {
        std::memset(st, 0, sizeof(*st));
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
        return 0;
    }
    try {
        Json meta = a->metaForPath(path);
        if (!meta.isObject() || meta.size() == 0) return -ENOENT;
        std::memset(st, 0, sizeof(*st));
        bool isFolder = meta.get("type").asString() == "folder";
        st->st_mode =
            isFolder ? S_IFDIR | 0755 : S_IFREG | 0644;
        st->st_nlink = 1;
        st->st_size = meta.get("size").asInt(0);
        st->st_mtime = static_cast<time_t>(meta.get("mtime").asNumber(0));
        st->st_ctime = static_cast<time_t>(meta.get("ctime").asNumber(0));
        st->st_atime = static_cast<time_t>(meta.get("atime").asNumber(0));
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
    try {
        std::string parentUid = a->uidForPath(path);
        Json items = a->api->itemList(a->volume, parentUid);
        for (const auto& item : items.array())
            filler(buf, item.get("name").asString().c_str(), nullptr, 0, FUSE_FILL_DIR_PLUS);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int fuse_mknod(const char* path, mode_t, dev_t) {
    return g_adapter->createFile(path, 0644) == 0 ? 0 : -EIO;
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
    try {
        // Check if file exists
        Json meta = g_adapter->metaForPath(path);
        (void)meta;
        return 0;
    } catch (const Error& e) {
        // If file doesn't exist and O_CREAT is set, just return success
        // The file will be created in fuse_release when data is written
        if (e.code() == Errc::NoEntry && (fi->flags & O_CREAT)) {
            return 0;
        }
        return e.posixCode();
    }
}

int fuse_read(const char* path, char* buf, size_t size, off_t off,
              struct fuse_file_info*) {
    return g_adapter->readFile(path, buf, size, off);
}

int fuse_write(const char* path, const char* buf, size_t size, off_t off,
               struct fuse_file_info*) {
    return g_adapter->writeFile(path, buf, size, off);
}

int fuse_truncate(const char* path, off_t size, struct fuse_file_info*) {
    (void)size;
    // simplified: rewrite path content as empty
    return g_adapter->writeFile(path, "", 0, 0) >= 0 ? 0 : -EIO;
}

int fuse_release(const char* path, struct fuse_file_info*) {
    auto* a = g_adapter;
    try {
        // First try to find buffer by uid
        std::string uid = a->uidForPath(path);
        auto it = a->writeBuffers_.find(uid);
        if (it != a->writeBuffers_.end()) {
            Json meta = a->metaForPath(path);
            std::string name = meta.get("name").asString();
            std::string parent = meta.get("parent").asString("0");
            a->api->itemPutData(a->volume, name, parent, it->second.data(),
                                it->second.size());
            a->writeBuffers_.erase(it);
            return 0;
        }
        // If not found by uid, try to find by path (new file)
        it = a->writeBuffers_.find(std::string(path));
        if (it != a->writeBuffers_.end()) {
            // Extract name and parent from path
            // Duplicate the logic from private methods
            std::string p = path;
            auto pos = p.rfind('/');
            std::string name = (pos == std::string::npos || pos == 0) ? p : p.substr(pos + 1);
            std::string dirPath = (pos == std::string::npos || pos == 0) ? "/" : p.substr(0, pos);
            std::string parent = (dirPath == "/" || dirPath.empty()) ? "0" : a->uidForPath(dirPath);
            a->api->itemPutData(a->volume, name, parent, it->second.data(),
                                it->second.size());
            a->writeBuffers_.erase(it);
            return 0;
        }
        // No data was written
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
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

FuseAdapter::FuseAdapter(AccessApiPtr apiPtr, std::string vol)
    : api(std::move(apiPtr)), volume(std::move(vol)) {}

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
    Json hits = api->itemFind(volume, parentQuery, "", false, 0, -1);
    if (hits.isArray() && hits.size() > 0) return hits.array()[0];
    throw Error(Errc::NoEntry, "no such path: " + path);
}

int FuseAdapter::createFile(const std::string& path, mode_t) {
    std::string name = basename(path);
    std::string parent = parentUidFor(dirname(path));
    try {
        api->itemPutData(volume, name, parent, "", 0);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::createDir(const std::string& path, mode_t) {
    std::string name = basename(path);
    std::string parent = parentUidFor(dirname(path));
    try {
        api->itemMkdir(volume, name, parent);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::readFile(const std::string& path, char* buf, size_t size,
                          off_t off) {
    try {
        Json meta = metaForPath(path);
        std::string uid = meta.get("uid").asString();
        std::string tmp = "/tmp/metafs-read." + std::to_string(::getpid());
        api->itemGet(volume, uid, tmp);
        FILE* f = std::fopen(tmp.c_str(), "rb");
        if (!f) {
            ::unlink(tmp.c_str());
            return -EIO;
        }
        ::fseek(f, static_cast<long>(off), SEEK_SET);
        size_t n = std::fread(buf, 1, size, f);
        std::fclose(f);
        ::unlink(tmp.c_str());
        return static_cast<int>(n);
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::writeFile(const std::string& path, const char* buf,
                           size_t size, off_t off) {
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

int FuseAdapter::removeFile(const std::string& path) {
    try {
        std::string uid = uidForPath(path);
        api->itemRm(volume, uid);
        pathCache_.erase(path);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::removeDir(const std::string& path) {
    try {
        std::string uid = uidForPath(path);
        api->itemRm(volume, uid);
        pathCache_.erase(path);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
    }
}

int FuseAdapter::renameItem(const std::string& from, const std::string& to) {
    try {
        std::string uid = uidForPath(from);
        std::string newName = basename(to);
        std::string newParent = parentUidFor(dirname(to));
        std::string oldParent = parentUidFor(dirname(from));
        if (oldParent != newParent) {
            api->itemMove(volume, uid, newParent);
        }
        api->itemRename(volume, uid, newName);
        pathCache_.erase(from);
        return 0;
    } catch (const Error& e) {
        return e.posixCode();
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
