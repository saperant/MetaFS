#pragma once

#include "accessapi/IAccessApi.hpp"

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace metafs {
namespace views {

// Tag views (US-20, docs/plans/tag-views.md), shared by every user
// interface: the ".tags/<tag>/<name>" tree, the paths configured in
// the ".tagviews.json" volume-root item ({"<tag>": "<path>"}) and the
// smart directories of ".smartdirs.json" ({"<virtual path>":
// "<key>/<key>:<strftime>/..."}): files appear under the virtual
// path in one directory per metadata key, e.g. {"Music":
// "audio.artist/audio.album"} -> Music/<artist>/<album>/<name>, or
// {"Photos": "image.mtime:%Y/image.mtime:%m"} -> Photos/<year>/
// <month>/<name>. FUSE mounts materialize them as directories; the
// CLI and the web server resolve paths through this same component.
//
// All methods take the Access API as a parameter (the FUSE daemon
// creates its API lazily, after libfuse has forked); the only state
// kept here is the parsed view configuration, cached on the config
// item's uid/mtime/size so edits are picked up live.
struct Resolved {
    bool virtualEntry = false;
    bool isDir = false;
    std::string uid;
    Json meta;
};

// A smart-directory level key: a dotted metadata key with an optional
// strftime format for numeric (epoch) values.
struct SmartKeySpec {
    std::string key;
    std::string fmt;
};

// A configured smart directory: files appear under <root> in one
// directory per key spec.
struct SmartDir {
    std::vector<std::string> root;
    std::vector<SmartKeySpec> keys;
};

class TagViews {
public:
    explicit TagViews(std::string volume);

    // Full resolution: the ".tags" tree first, then the real tree, then
    // the configured view paths, then the smart directories. A real
    // item shadows a virtual path. Throws Error(NoEntry) when nothing
    // matches.
    Resolved resolve(IAccessApi& api, const std::string& path);

    // Names visible in a directory: real children merged with virtual
    // entries — ".tags" at the volume root, tag sub-directories, the
    // view-mapped items at their configured paths. Colliding names are
    // reachable in the explicit "<name>~<uid>" form.
    std::vector<std::string> dirEntries(IAccessApi& api,
                                         const std::string& path);

    // True when a mutating operation must not touch this path: the
    // ".tags" tree and virtual view entries are read-only. With
    // creating=true a non-existing path is judged by its parent (only
    // real directories accept new items).
    bool blockedForWrite(IAccessApi& api, const std::string& path,
                         bool creating);

private:
    Resolved resolveTags(IAccessApi& api, const std::vector<std::string>& segs);
    Resolved resolveView(IAccessApi& api, const std::vector<std::string>& segs);
    Resolved resolveSmart(IAccessApi& api,
                          const std::vector<std::string>& segs);
    std::vector<std::string> tagDirEntries(IAccessApi& api,
                                           const std::vector<std::string>& segs);
    std::map<std::string, std::vector<std::string>> viewConfigComps(
        IAccessApi& api);
    std::vector<SmartDir> smartDirs(IAccessApi& api);
    void refreshViewConfig(IAccessApi& api);
    void refreshSmartConfig(IAccessApi& api);

    std::string volume_;
    // parsed ".tagviews.json" (tag -> path) and ".smartdirs.json"
    // (virtual path -> key specs), guarded by mtx_
    std::mutex mtx_;
    std::map<std::string, std::string> viewConfig_;
    std::string viewConfigStamp_;
    bool viewConfigLoaded_ = false;
    std::map<std::string, std::string> smartConfig_;
    std::string smartConfigStamp_;
    bool smartConfigLoaded_ = false;
};

}  // namespace views
}  // namespace metafs
