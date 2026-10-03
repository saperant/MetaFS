#include "accessapi/TagViews.hpp"

#include "core/entities/Errors.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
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
        return resolveView(api, segs);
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
