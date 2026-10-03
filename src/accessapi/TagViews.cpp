#include "accessapi/TagViews.hpp"

#include "core/entities/Errors.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <set>

namespace metafs {
namespace views {
namespace {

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

// Walk the real parent/name hierarchy. Throws NoEntry when a component
// does not exist.
Json realResolve(IAccessApi& api, const std::string& vol,
                 const std::vector<std::string>& segs) {
    std::string parent = "0";
    Json cur;
    for (const auto& seg : segs) {
        Json q = Json::makeObject();
        q.set("parent", parent);
        q.set("name", seg);
        Json hits = api.itemFind(vol, q, "", false, 0, -1);
        if (!hits.isArray() || hits.size() == 0)
            throw Error(Errc::NoEntry, "no such path: /" +
                                           joinSegments(segs, 0, segs.size() - 1));
        cur = hits.array()[0];
        parent = cur.get("uid").asString();
    }
    return cur;
}

std::string dirname(const std::string& path) {
    auto pos = path.rfind('/');
    if (pos == std::string::npos || pos == 0) return "/";
    return path.substr(0, pos);
}

// ---- smart directories ----

// A usable directory name from a metadata value: "/" would create
// spurious path levels, "."/".." escape the tree, "" is no entry.
// Empty result means the item does not belong at this level.
std::string dirName(std::string v) {
    if (v.empty() || v == "." || v == "..") return "";
    for (char& c : v)
        if (c == '/') c = '_';
    return v;
}

// The directory name an item takes at a smart-directory level: a
// string value as-is, a numeric epoch through the optional strftime
// format (local time). "" when the key is absent or unusable.
std::string smartValue(const SmartKeySpec& spec, const Json& meta) {
    Json v = meta.getPath(spec.key);
    if (v.isString()) return dirName(v.asString());
    if (v.isNumber()) {
        char buf[64];
        if (spec.fmt.empty()) {
            std::snprintf(buf, sizeof(buf), "%g", v.asNumber(0));
        } else {
            time_t t = static_cast<time_t>(v.asNumber(0));
            struct tm tmv {};
            if (!::localtime_r(&t, &tmv)) return "";
            size_t n = ::strftime(buf, sizeof(buf), spec.fmt.c_str(), &tmv);
            if (n == 0) return "";
        }
        return dirName(buf);
    }
    return "";
}

// The smart directory a path segment list starts with (nullptr when
// the path is outside every smart tree).
const SmartDir* smartDirAt(const std::vector<SmartDir>& dirs,
                                     const std::vector<std::string>& segs,
                                     size_t& extra) {
    for (const auto& sd : dirs) {
        if (segs.size() < sd.root.size() ||
            !std::equal(sd.root.begin(), sd.root.end(), segs.begin()))
            continue;
        extra = segs.size() - sd.root.size();
        return &sd;
    }
    return nullptr;
}

// Items of a smart tree whose first-level key exists and whose
// already-matched directory components match the path segments.
std::vector<Json> smartMatches(IAccessApi& api, const std::string& vol,
                               const SmartDir& sd,
                               const std::vector<std::string>& segs,
                               size_t matched) {
    Json q = Json::makeObject();
    Json cond = Json::makeObject();
    cond.set("$exists", true);
    // query keys are flat dotted paths (the engine resolves them via
    // getPath), like `mfs find audio.artist:...`
    q.set(sd.keys[0].key, cond);
    Json hits = api.itemFind(vol, q, "uid", false, 0, -1);
    std::vector<Json> out;
    if (!hits.isArray()) return out;
    for (const auto& h : hits.array()) {
        bool ok = true;
        for (size_t i = 0; i < matched && ok; ++i)
            if (smartValue(sd.keys[i], h) != segs[sd.root.size() + i])
                ok = false;
        if (ok) out.push_back(h);
    }
    return out;
}

}  // namespace

TagViews::TagViews(std::string volume) : volume_(std::move(volume)) {}

Resolved TagViews::resolve(IAccessApi& api, const std::string& path) {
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
        return resolveTags(api, segs);
    }
    // the real tree shadows view paths: a mapped path that exists as a
    // real directory merges both (see dirEntries)
    try {
        r.meta = realResolve(api, volume_, segs);
    } catch (const Error& e) {
        if (e.code() != Errc::NoEntry) throw;
        try {
            return resolveView(api, segs);
        } catch (const Error& e2) {
            if (e2.code() != Errc::NoEntry) throw;
            return resolveSmart(api, segs);
        }
    }
    r.uid = r.meta.get("uid").asString();
    r.isDir = r.meta.get("type").asString() == "folder";
    return r;
}

Resolved TagViews::resolveTags(IAccessApi& api,
                               const std::vector<std::string>& segs) {
    // segs[0] == ".tags": components segs[1..] walk the tag hierarchy
    const size_t n = segs.size() - 1;
    std::vector<Json> tagged = taggedItems(api, volume_);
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
            r.meta = resolveNameUnderTag(items, segs, k + 1, api, volume_);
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

Resolved TagViews::resolveView(IAccessApi& api,
                               const std::vector<std::string>& segs) {
    std::map<std::string, std::vector<std::string>> cfg = viewConfigComps(api);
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
        std::vector<Json> items = itemsWithTag(api, volume_, *vp.second);
        try {
            Resolved r;
            r.virtualEntry = true;
            r.meta = resolveNameUnderTag(items, segs, vp.first.size(), api,
                                         volume_);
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

Resolved TagViews::resolveSmart(IAccessApi& api,
                                const std::vector<std::string>& segs) {
    std::vector<SmartDir> dirs = smartDirs(api);
    size_t extra = 0;
    const SmartDir* sd = smartDirAt(dirs, segs, extra);
    if (!sd) throw Error(Errc::NoEntry, "no such path");
    Resolved r;
    r.virtualEntry = true;
    if (extra <= sd->keys.size()) {
        // a virtual directory level; deeper levels must exist among
        // the items (an unmatched component is not a directory)
        if (extra >= 1 &&
            smartMatches(api, volume_, *sd, segs, extra).empty())
            throw Error(Errc::NoEntry, "no such smart directory");
        r.isDir = true;
        return r;
    }
    if (extra == sd->keys.size() + 1) {
        // a file: the full key chain matched, then the item name
        std::vector<Json> items =
            smartMatches(api, volume_, *sd, segs, sd->keys.size());
        const std::string& leaf = segs.back();
        const Json* match = nullptr;
        size_t matches = 0;
        for (const auto& it : items)
            if (it.get("name").asString() == leaf) {
                match = &it;
                ++matches;
            }
        if (matches == 0) {
            auto tilde = leaf.rfind('~');
            if (tilde != std::string::npos && tilde > 0) {
                std::string base = leaf.substr(0, tilde);
                std::string uid = leaf.substr(tilde + 1);
                for (const auto& it : items)
                    if (it.get("name").asString() == base &&
                        it.get("uid").asString() == uid) {
                        match = &it;
                        ++matches;
                    }
            }
        }
        if (matches != 1)
            throw Error(Errc::NoEntry,
                        matches > 1
                            ? "ambiguous smart directory name (use <name>~<uid>)"
                            : "no such path");
        r.meta = *match;
        r.uid = r.meta.get("uid").asString();
        r.isDir = r.meta.get("type").asString() == "folder";
        return r;
    }
    throw Error(Errc::NoEntry, "no such path");
}

std::vector<std::string> TagViews::dirEntries(IAccessApi& api,
                                              const std::string& path) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& name) {
        if (seen.insert(name).second) out.push_back(name);
    };
    std::vector<std::string> segs = splitSegments(path);
    if (!segs.empty() && segs[0] == ".tags") return tagDirEntries(api, segs);
    // real children
    bool realDir = false;
    try {
        Json dirMeta;
        if (segs.empty()) {
            realDir = true;
        } else {
            dirMeta = realResolve(api, volume_, segs);
            realDir = true;
        }
        std::string parentUid = "0";
        if (!segs.empty()) parentUid = dirMeta.get("uid").asString();
        Json items = api.itemList(volume_, parentUid);
        for (const auto& item : items.array())
            add(item.get("name").asString());
    } catch (const Error&) {
        realDir = false;
    }
    if (segs.empty()) add(".tags");
    std::map<std::string, std::vector<std::string>> cfg = viewConfigComps(api);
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
        std::vector<Json> items = itemsWithTag(api, volume_, kv.first);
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
    // smart directories: roots appear at their configured level,
    // deeper levels show the distinct metadata values; the last level
    // shows the matching file names
    for (const auto& sd : smartDirs(api)) {
        if (segs.size() < sd.root.size()) {
            if (std::equal(segs.begin(), segs.end(), sd.root.begin()))
                add(sd.root[segs.size()]);
            continue;
        }
        if (!std::equal(sd.root.begin(), sd.root.end(), segs.begin()))
            continue;
        size_t extra = segs.size() - sd.root.size();
        if (extra > sd.keys.size()) continue;
        std::vector<Json> items =
            smartMatches(api, volume_, sd, segs, extra);
        if (extra == sd.keys.size()) {
            // the leaf: file names (disambiguated on collision)
            std::map<std::string, std::vector<const Json*>> leafNames;
            for (const auto& item : items)
                leafNames[item.get("name").asString()].push_back(&item);
            for (const auto& kv : leafNames) {
                if (kv.second.size() == 1 && seen.insert(kv.first).second) {
                    out.push_back(kv.first);
                    continue;
                }
                for (const auto* item : kv.second)
                    add(kv.first + "~" + item->get("uid").asString());
            }
        } else {
            // an intermediate level: the distinct values of this key
            std::set<std::string> values;
            for (const auto& item : items) {
                std::string v = smartValue(sd.keys[extra], item);
                if (!v.empty()) values.insert(v);
            }
            for (const auto& v : values) add(v);
        }
    }
    // children of a virtual folder reached through a view
    if (!realDir) {
        try {
            Resolved r = resolve(api, path);
            if (r.virtualEntry && !r.uid.empty() && r.isDir) {
                Json items = api.itemList(volume_, r.uid);
                for (const auto& item : items.array())
                    add(item.get("name").asString());
            }
        } catch (const Error&) {
            // nothing virtual here
        }
    }
    return out;
}

std::vector<std::string> TagViews::tagDirEntries(
    IAccessApi& api, const std::vector<std::string>& segs) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& name) {
        if (seen.insert(name).second) out.push_back(name);
    };
    std::vector<Json> tagged = taggedItems(api, volume_);
    std::set<std::string> allTags;
    for (const auto& item : tagged)
        for (const auto& t : tagsOf(item)) allTags.insert(t);
    auto tagExists = [&](const std::string& t) {
        auto it = allTags.lower_bound(t);
        if (it == allTags.end()) return false;
        if (it->compare(0, t.size(), t) != 0) return false;
        return it->size() == t.size() || (*it)[t.size()] == '/';
    };
    // the tag prefix this directory represents ("" for ".tags" itself)
    std::string prefix =
        segs.size() > 1 ? joinSegments(segs, 1, segs.size() - 1) : "";
    // A path below a tag can name a tagged folder item: its real
    // children are the entries. Same precedence as resolveTags — the
    // tag hierarchy (a full prefix that is a tag) wins over item
    // names — so only paths that are NOT tag prefixes resolve here.
    if (segs.size() > 2 && !tagExists(prefix)) {
        for (size_t k = segs.size() - 2; k >= 1; --k) {
            std::string tag = joinSegments(segs, 1, k);
            if (!tagExists(tag)) continue;
            std::vector<Json> items;
            for (const auto& item : tagged)
                for (const auto& t : tagsOf(item)) {
                    if (t == tag) {
                        items.push_back(item);
                        break;
                    }
                }
            try {
                Json dirItem =
                    resolveNameUnderTag(items, segs, k + 1, api, volume_);
                if (dirItem.get("type").asString() == "folder") {
                    Json kids =
                        api.itemList(volume_, dirItem.get("uid").asString());
                    for (const auto& kid : kids.array())
                        add(kid.get("name").asString());
                }
                return out;
            } catch (const Error& e) {
                if (e.code() != Errc::NoEntry) throw;
                // no such item under this tag: try a shorter tag prefix
            }
        }
    }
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
        std::map<std::string, std::vector<const Json*>> byName;
        for (const auto& item : tagged) {
            for (const auto& t : tagsOf(item)) {
                if (t != prefix) continue;
                byName[item.get("name").asString()].push_back(&item);
                break;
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

void TagViews::refreshViewConfig(IAccessApi& api) {
    // mtx_ held
    Json q = Json::makeObject();
    q.set("name", ".tagviews.json");
    q.set("parent", "0");
    Json hits;
    try {
        hits = api.itemFind(volume_, q, "", false, 0, -1);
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
        api.itemGetContent(
            volume_, meta.get("uid").asString(),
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

std::map<std::string, std::vector<std::string>> TagViews::viewConfigComps(
    IAccessApi& api) {
    std::lock_guard<std::mutex> lock(mtx_);
    refreshViewConfig(api);
    std::map<std::string, std::vector<std::string>> out;
    for (const auto& kv : viewConfig_)
        out[kv.first] = splitSegments(kv.second);
    return out;
}

void TagViews::refreshSmartConfig(IAccessApi& api) {
    // mtx_ held
    Json q = Json::makeObject();
    q.set("name", ".smartdirs.json");
    q.set("parent", "0");
    Json hits;
    try {
        hits = api.itemFind(volume_, q, "", false, 0, -1);
    } catch (const Error&) {
        return;  // keep the last known configuration
    }
    if (!hits.isArray() || hits.size() == 0) {
        if (smartConfigStamp_ != "-") {
            smartConfig_.clear();
            smartConfigLoaded_ = true;
            smartConfigStamp_ = "-";
        }
        return;
    }
    Json meta = hits.array()[0];
    std::string stamp = meta.get("uid").asString() + ":" +
                        std::to_string(meta.get("mtime").asNumber(0)) + ":" +
                        std::to_string(meta.get("size").asInt(0));
    if (smartConfigLoaded_ && stamp == smartConfigStamp_) return;
    std::string content;
    try {
        api.itemGetContent(
            volume_, meta.get("uid").asString(),
            [&](const uint8_t* p, int64_t len) {
                content.append(reinterpret_cast<const char*>(p),
                               static_cast<size_t>(len));
            });
    } catch (const Error&) {
        return;
    }
    Json cfg;
    smartConfig_.clear();
    if (Json::parse(content, cfg) && cfg.isObject()) {
        for (const auto& kv : cfg.object()) {
            if (!kv.second.isString()) continue;
            std::string root = kv.first;
            std::string keys = kv.second.asString();
            std::vector<std::string> rootComps = splitSegments(root);
            std::vector<std::string> keyComps = splitSegments(keys);
            bool ok = !rootComps.empty() && !keyComps.empty();
            for (const auto& c : rootComps)
                if (c == ".." || c == "." || c == ".tags") ok = false;
            for (const auto& k : keyComps)
                if (k.empty() || k == ".." || k == ".") ok = false;
            if (ok) smartConfig_[root] = keys;
        }
    }
    smartConfigLoaded_ = true;
    smartConfigStamp_ = stamp;
}

std::vector<SmartDir> TagViews::smartDirs(IAccessApi& api) {
    std::lock_guard<std::mutex> lock(mtx_);
    refreshSmartConfig(api);
    std::vector<SmartDir> out;
    for (const auto& kv : smartConfig_) {
        SmartDir sd;
        sd.root = splitSegments(kv.first);
        for (const std::string& spec : splitSegments(kv.second)) {
            // "<dotted.key>" or "<dotted.key>:<strftime>"
            auto colon = spec.find(':');
            SmartKeySpec ks;
            ks.key = colon == std::string::npos
                         ? spec
                         : spec.substr(0, colon);
            ks.fmt = colon == std::string::npos
                         ? std::string()
                         : spec.substr(colon + 1);
            bool valid = !ks.key.empty() && ks.key != "." && ks.key != "..";
            for (char c : ks.key)
                if (c == '/' || c == '*') valid = false;
            if (ks.fmt.empty() && colon != std::string::npos) valid = false;
            if (!valid) {
                sd.keys.clear();
                break;
            }
            sd.keys.push_back(std::move(ks));
        }
        if (!sd.keys.empty()) out.push_back(std::move(sd));
    }
    // longest roots first, for deterministic overlap resolution
    std::stable_sort(out.begin(), out.end(),
                     [](const SmartDir& a, const SmartDir& b) {
                         return a.root.size() > b.root.size();
                     });
    return out;
}

bool TagViews::blockedForWrite(IAccessApi& api, const std::string& path,
                               bool creating) {
    std::vector<std::string> segs = splitSegments(path);
    if (!segs.empty() && segs[0] == ".tags") return true;
    Resolved r;
    try {
        r = resolve(api, path);
        return r.virtualEntry;
    } catch (const Error& e) {
        if (e.code() != Errc::NoEntry) return true;  // unverifiable: refuse
        if (!creating) return false;
        // a new entry needs a real parent directory
        std::string dir = dirname(path);
        if (dir == "/" || dir.empty()) return false;
        try {
            Resolved parent = resolve(api, dir);
            return parent.virtualEntry;
        } catch (const Error&) {
            return true;
        }
    }
}

}  // namespace views
}  // namespace metafs
