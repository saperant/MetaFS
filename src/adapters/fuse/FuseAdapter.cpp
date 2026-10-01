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

// ---- tag views (US-20): path helpers over the Access API queries ----

std::vector<std::string> splitSegments(const std::string& path) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : path) {
        if (c == '/') {
            if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

// join segments [from, to] with '/' (inclusive bounds, from <= to)
std::string joinSegments(const std::vector<std::string>& segs, size_t from,
                         size_t to) {
    std::string out;
    for (size_t i = from; i <= to && i < segs.size(); ++i) {
        if (!out.empty()) out += '/';
        out += segs[i];
    }
    return out;
}

std::vector<std::string> tagsOf(const Json& meta) {
    std::vector<std::string> out;
    Json tags = meta.get("tags");
    if (tags.isArray())
        for (const auto& t : tags.array()) out.push_back(t.asString());
    return out;
}

// Items carrying an exact tag ({tags: tag} matches arrays by containment).
std::vector<Json> itemsWithTag(IAccessApi& api, const std::string& vol,
                               const std::string& tag) {
    Json q = Json::makeObject();
    q.set("tags", tag);
    Json hits = api.itemFind(vol, q, "uid", false, 0, -1);
    std::vector<Json> out;
    if (hits.isArray())
        for (const auto& h : hits.array()) out.push_back(h);
    return out;
}

// All items with any tag.
std::vector<Json> taggedItems(IAccessApi& api, const std::string& vol) {
    Json q = Json::makeObject();
    Json cond = Json::makeObject();
    cond.set("$exists", true);
    q.set("tags", cond);
    Json hits = api.itemFind(vol, q, "", false, 0, -1);
    std::vector<Json> out;
    if (hits.isArray())
        for (const auto& h : hits.array()) out.push_back(h);
    return out;
}

// Resolve a leaf name (with optional "<name>~<uid>" disambiguator) among
// items carrying a tag, then descend through the remaining path
// components via the real parent/name hierarchy. Returns the item meta.
Json resolveNameUnderTag(const std::vector<Json>& items,
                         const std::vector<std::string>& segs,
                         size_t nameIdx, IAccessApi& api,
                         const std::string& vol) {
    const std::string& name = segs[nameIdx];
    const Json* match = nullptr;
    size_t matches = 0;
    for (const auto& it : items) {
        if (it.get("name").asString() == name) {
            match = &it;
            ++matches;
        }
    }
    if (matches == 0) {
        auto tilde = name.rfind('~');
        if (tilde != std::string::npos && tilde > 0) {
            std::string base = name.substr(0, tilde);
            std::string uid = name.substr(tilde + 1);
            for (const auto& it : items) {
                if (it.get("name").asString() == base &&
                    it.get("uid").asString() == uid) {
                    match = &it;
                    ++matches;
                }
            }
        }
    }
    if (matches != 1)
        throw Error(Errc::NoEntry,
                    matches > 1 ? "ambiguous tag view name (use <name>~<uid>)"
                                : "no such path");
    Json cur = *match;
    for (size_t i = nameIdx + 1; i < segs.size(); ++i) {
        if (cur.get("type").asString() != "folder")
            throw Error(Errc::NoEntry, "not a folder in tag view");
        Json q = Json::makeObject();
        q.set("parent", cur.get("uid").asString());
        q.set("name", segs[i]);
        Json hits = api.itemFind(vol, q, "", false, 0, -1);
        if (!hits.isArray() || hits.size() == 0)
            throw Error(Errc::NoEntry, "no such path");
        cur = hits.array()[0];
    }
    return cur;
}

int fuse_getattr(const char* path, struct stat* st, struct fuse_file_info*) {
    auto* a = g_adapter;
    if (std::strcmp(path, "/") == 0) {
        std::memset(st, 0, sizeof(*st));
        st->st_mode = S_IFDIR | 0755;
        st->st_nlink = 2;
        return 0;
    }
    // created but not yet written: an empty regular file
    std::lock_guard<std::recursive_mutex> lock(a->mtx);
    if (a->pendingFiles_.count(path) > 0) {
        std::memset(st, 0, sizeof(*st));
        st->st_mode = S_IFREG | 0644;
        st->st_nlink = 1;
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
    try {
        FuseAdapter::Resolved r = g_adapter->resolve(path);
        (void)r;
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
    int rc = g_adapter->writeFile(path, "", 0, 0);
    return rc >= 0 ? 0 : rc;
}

int fuse_release(const char* path, struct fuse_file_info*) {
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
    : volume(std::move(vol)), api_(std::move(api)) {}

FuseAdapter::FuseAdapter(std::function<AccessApiPtr()> factory,
                         std::string vol)
    : volume(std::move(vol)), apiFactory_(std::move(factory)) {}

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
    Resolved r;
    if (path == "/" || path.empty()) {
        r.isDir = true;
        return r;
    }
    std::vector<std::string> segs = splitSegments(path);
    if (segs.empty()) {
        r.isDir = true;
        return r;
    }
    if (segs[0] == ".tags") {
        r.virtualEntry = true;
        if (segs.size() == 1) {
            r.isDir = true;
            return r;
        }
        return resolveTags(segs);
    }
    // the real tree shadows view paths: a mapped path that exists as a
    // real directory merges both (see dirEntries)
    try {
        r.meta = metaForPath(path);
    } catch (const Error& e) {
        if (e.code() != Errc::NoEntry) throw;
        return resolveView(segs);
    }
    r.uid = r.meta.get("uid").asString();
    r.isDir = r.meta.get("type").asString() == "folder";
    return r;
}

FuseAdapter::Resolved FuseAdapter::resolveTags(
    const std::vector<std::string>& segs) {
    // segs[0] == ".tags": components segs[1..] walk the tag hierarchy
    const size_t n = segs.size() - 1;
    std::vector<Json> tagged = taggedItems(*api(), volume);
    std::set<std::string> allTags;
    for (const auto& item : tagged)
        for (const auto& t : tagsOf(item)) allTags.insert(t);
    auto tagExists = [&](const std::string& t) {
        auto it = allTags.lower_bound(t);
        if (it == allTags.end()) return false;
        if (it->compare(0, t.size(), t) != 0) return false;
        return it->size() == t.size() || (*it)[t.size()] == '/';
    };
    // longest tag prefix first: the tag hierarchy wins over file names
    for (size_t k = n; k >= 1; --k) {
        std::string tag = joinSegments(segs, 1, k);
        if (!tagExists(tag)) continue;
        if (k == n) {  // a directory in the tag hierarchy
            Resolved r;
            r.virtualEntry = true;
            r.isDir = true;
            return r;
        }
        std::vector<Json> items;
        for (const auto& item : tagged)
            for (const auto& t : tagsOf(item)) {
                if (t == tag) {
                    items.push_back(item);
                    break;
                }
            }
        try {
            Resolved r;
            r.virtualEntry = true;
            r.meta = resolveNameUnderTag(items, segs, k + 1, *api(), volume);
            r.uid = r.meta.get("uid").asString();
            r.isDir = r.meta.get("type").asString() == "folder";
            return r;
        } catch (const Error& e) {
            if (e.code() != Errc::NoEntry) throw;
            // no such name under this tag: try a shorter tag prefix
        }
    }
    throw Error(Errc::NoEntry, "no such path in .tags: /" +
                                  joinSegments(segs, 0, segs.size() - 1));
}

FuseAdapter::Resolved FuseAdapter::resolveView(
    const std::vector<std::string>& segs) {
    std::map<std::string, std::vector<std::string>> cfg = viewConfigComps();
    // longest configured paths first, for determinism
    std::vector<std::pair<std::vector<std::string>, const std::string*>> vps;
    for (const auto& kv : cfg) vps.push_back({kv.second, &kv.first});
    std::stable_sort(vps.begin(), vps.end(),
                     [](const auto& a, const auto& b) {
                         return a.first.size() > b.first.size();
                     });
    // an ancestor (or the root) of a view path: a virtual directory
    for (const auto& vp : vps) {
        if (segs.size() <= vp.first.size() &&
            std::equal(segs.begin(), segs.end(), vp.first.begin())) {
            Resolved r;
            r.virtualEntry = true;
            r.isDir = true;
            return r;
        }
    }
    // a view path is a strict prefix: resolve the rest under its tag
    for (const auto& vp : vps) {
        if (vp.first.size() >= segs.size()) continue;
        if (!std::equal(vp.first.begin(), vp.first.end(), segs.begin()))
            continue;
        std::vector<Json> items = itemsWithTag(*api(), volume, *vp.second);
        try {
            Resolved r;
            r.virtualEntry = true;
            r.meta = resolveNameUnderTag(items, segs, vp.first.size(),
                                          *api(), volume);
            r.uid = r.meta.get("uid").asString();
            r.isDir = r.meta.get("type").asString() == "folder";
            return r;
        } catch (const Error& e) {
            if (e.code() != Errc::NoEntry) throw;
            // maybe another view covers this path
        }
    }
    throw Error(Errc::NoEntry, "no such path");
}

std::vector<std::string> FuseAdapter::dirEntries(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& name) {
        if (seen.insert(name).second) out.push_back(name);
    };
    std::vector<std::string> segs = splitSegments(path);
    if (!segs.empty() && segs[0] == ".tags") return tagDirEntries(segs);
    // real children
    bool realDir = false;
    try {
        std::string parentUid =
            (path == "/" || path.empty()) ? "0" : uidForPath(path);
        Json items = api()->itemList(volume, parentUid);
        realDir = true;
        for (const auto& item : items.array())
            add(item.get("name").asString());
    } catch (const Error&) {
        // not a real directory: virtual entries only
    }
    if (segs.empty()) add(".tags");
    std::map<std::string, std::vector<std::string>> cfg = viewConfigComps();
    // ancestors of a view path see the next configured component
    for (const auto& kv : cfg) {
        if (segs.size() < kv.second.size() &&
            std::equal(segs.begin(), segs.end(), kv.second.begin()))
            add(kv.second[segs.size()]);
    }
    // the view path itself merges the mapped items into the listing
    std::vector<Json> viewItems;
    for (const auto& kv : cfg) {
        if (segs.size() != kv.second.size() ||
            !std::equal(segs.begin(), segs.end(), kv.second.begin()))
            continue;
        std::vector<Json> items = itemsWithTag(*api(), volume, kv.first);
        for (const auto& item : items) viewItems.push_back(item);
    }
    // colliding names (against real children or each other) are only
    // reachable in the explicit "<name>~<uid>" form
    std::map<std::string, std::vector<const Json*>> byName;
    for (const auto& item : viewItems)
        byName[item.get("name").asString()].push_back(&item);
    for (const auto& kv : byName) {
        if (kv.second.size() == 1 && seen.insert(kv.first).second) {
            out.push_back(kv.first);
            continue;
        }
        for (const auto& item : kv.second)
            add(kv.first + "~" + item->get("uid").asString());
    }
    // children of a virtual folder reached through a view
    if (!realDir) {
        try {
            Resolved r = resolve(path);
            if (r.virtualEntry && !r.uid.empty() && r.isDir) {
                Json items = api()->itemList(volume, r.uid);
                for (const auto& item : items.array())
                    add(item.get("name").asString());
            }
        } catch (const Error&) {
            // nothing virtual here
        }
    }
    return out;
}

std::vector<std::string> FuseAdapter::tagDirEntries(
    const std::vector<std::string>& segs) {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& name) {
        if (seen.insert(name).second) out.push_back(name);
    };
    std::vector<Json> tagged = taggedItems(*api(), volume);
    // the tag prefix this directory represents ("" for ".tags" itself)
    std::string prefix =
        segs.size() > 1 ? joinSegments(segs, 1, segs.size() - 1) : "";
    // deeper tags show up as sub-directories
    std::set<std::string> childDirs;
    for (const auto& item : tagged) {
        for (const auto& t : tagsOf(item)) {
            if (prefix.empty()) {
                auto pos = t.find('/');
                childDirs.insert(pos == std::string::npos
                                     ? t
                                     : t.substr(0, pos));
            } else if (t.size() > prefix.size() + 1 &&
                       t.compare(0, prefix.size(), prefix) == 0 &&
                       t[prefix.size()] == '/') {
                std::string rest = t.substr(prefix.size() + 1);
                auto pos = rest.find('/');
                childDirs.insert(pos == std::string::npos
                                     ? rest
                                     : rest.substr(0, pos));
            }
        }
    }
    for (const auto& d : childDirs) add(d);
    // items with the exact tag are this directory's files
    if (!prefix.empty()) {
        // colliding names are only reachable in the explicit
        // "<name>~<uid>" form (the bare name would not resolve)
        std::map<std::string, std::vector<const Json*>> byName;
        for (const auto& item : tagged) {
            for (const auto& t : tagsOf(item)) {
                if (t == prefix) {
                    byName[item.get("name").asString()].push_back(&item);
                    break;
                }
            }
        }
        for (const auto& kv : byName) {
            if (kv.second.size() == 1 && seen.insert(kv.first).second) {
                out.push_back(kv.first);
                continue;
            }
            for (const auto& item : kv.second)
                add(kv.first + "~" + item->get("uid").asString());
        }
    }
    return out;
}

void FuseAdapter::refreshViewConfig() {
    // mtx held
    Json q = Json::makeObject();
    q.set("name", ".tagviews.json");
    q.set("parent", "0");
    Json hits;
    try {
        hits = api()->itemFind(volume, q, "", false, 0, -1);
    } catch (const Error&) {
        return;  // keep the last known configuration
    }
    if (!hits.isArray() || hits.size() == 0) {
        if (viewConfigStamp_ != "-") {
            viewConfig_.clear();
            viewConfigLoaded_ = true;
            viewConfigStamp_ = "-";
        }
        return;
    }
    Json meta = hits.array()[0];
    std::string stamp = meta.get("uid").asString() + ":" +
                        std::to_string(meta.get("mtime").asNumber(0)) + ":" +
                        std::to_string(meta.get("size").asInt(0));
    if (viewConfigLoaded_ && stamp == viewConfigStamp_) return;
    std::string content;
    try {
        api()->itemGetContent(
            volume, meta.get("uid").asString(),
            [&](const uint8_t* p, int64_t len) {
                content.append(reinterpret_cast<const char*>(p),
                               static_cast<size_t>(len));
            });
    } catch (const Error&) {
        return;
    }
    Json cfg;
    viewConfig_.clear();
    if (Json::parse(content, cfg) && cfg.isObject()) {
        for (const auto& kv : cfg.object()) {
            if (!kv.second.isString()) continue;
            std::string p = kv.second.asString();
            std::vector<std::string> comps = splitSegments(p);
            bool ok = !comps.empty() && comps[0] != ".tags";
            for (const auto& c : comps)
                if (c == ".." || c == ".") ok = false;
            if (ok) viewConfig_[kv.first] = p;
        }
    }
    viewConfigLoaded_ = true;
    viewConfigStamp_ = stamp;
}

std::map<std::string, std::vector<std::string>>
FuseAdapter::viewConfigComps() {
    std::lock_guard<std::recursive_mutex> lock(mtx);
    refreshViewConfig();
    std::map<std::string, std::vector<std::string>> out;
    for (const auto& kv : viewConfig_)
        out[kv.first] = splitSegments(kv.second);
    return out;
}

bool FuseAdapter::blockedForWrite(const std::string& path, bool creating) {
    std::vector<std::string> segs = splitSegments(path);
    if (!segs.empty() && segs[0] == ".tags") return true;
    Resolved r;
    try {
        r = resolve(path);
        return r.virtualEntry;
    } catch (const Error& e) {
        if (e.code() != Errc::NoEntry) return true;  // unverifiable: refuse
        if (!creating) return false;
        // a new entry needs a real parent directory
        std::string dir = dirname(path);
        if (dir == "/" || dir.empty()) return false;
        try {
            Resolved parent = resolve(dir);
            return parent.virtualEntry;
        } catch (const Error&) {
            return true;
        }
    }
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
        std::string tmp = "/tmp/metafs-read." + std::to_string(::getpid());
        api()->itemGet(volume, r.uid, tmp);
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
