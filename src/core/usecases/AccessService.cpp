#include "core/usecases/AccessService.hpp"
#include "core/citation/CitationFormat.hpp"
#include <algorithm>
#include <atomic>
#include <random>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace metafs {
namespace {
int64_t nowSec() { return ::time(nullptr); }
std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return s;
}
// A 64-hex identity string from a unique seed: FNV-1a followed by an
// xorshift expansion (same shape as the content hash, but decoupled
// from it — see itemPut).
std::string uniqueUidHex(const std::string& seed) {
    static std::atomic<int64_t> counter{0};
    int64_t seq = counter.fetch_add(1) + 1;
    std::string s = seed + "|" + std::to_string(::time(nullptr)) + "|" +
                    std::to_string(seq) + "|" + std::to_string(::clock());
    unsigned long long h = 1469598103934665603ULL;
    for (char ch : s) {
        unsigned char c = static_cast<unsigned char>(ch);
        h ^= c;
        h *= 1099511628211ULL;
    }
    char buf[65];
    for (int i = 0; i < 16; ++i) {
        h ^= h << 13;
        h ^= h >> 7;
        h ^= h << 17;
        std::snprintf(buf + i * 4, 5, "%04llx", h & 0xFFFFULL);
    }
    buf[64] = 0;
    return std::string(buf);
}

std::string folderUid(const std::string& name) {
    return uniqueUidHex("folder|" + name);
}

// Fresh identity for a stored item: decoupled from the content hash so
// identical content may exist as separate items (two empty files, the
// same PDF under two names, ...). Storage stays content-addressed;
// `dup` reports live items sharing a hash.
std::string itemUid(const std::string& hash, const std::string& name,
                    const std::string& parent) {
    return uniqueUidHex("item|" + hash + "|" + name + "|" + parent);
}
bool textMime(const std::string& mime) {
    return mime == "text/plain" || mime == "text/html" ||
           mime == "text/markdown" || mime == "text/css" ||
           mime == "text/xml" || mime == "application/json";
}

// ---- aggregation pipeline (spec programming.md section 5, personas P2 9) ----

Json aggDeepCopy(const Json& v) {
    if (v.isArray()) {
        Json out = Json::makeArray();
        for (const auto& e : v.array()) out.push(aggDeepCopy(e));
        return out;
    }
    if (v.isObject()) {
        Json out = Json::makeObject();
        for (const auto& kv : v.object())
            out.set(kv.first, aggDeepCopy(kv.second));
        return out;
    }
    return v;
}

struct Accum {
    std::string op;
    double sum = 0;
    double count = 0;
    double minv = 0;
    double maxv = 0;
    bool seen = false;
    bool setMode = false;
    std::vector<Json> values;
};

Json exprValue(const Json& e, const Json& doc) {
    if (e.isString()) {
        const std::string& s = e.asString();
        if (!s.empty() && s[0] == '$') return doc.getPath(s.substr(1));
        return e;
    }
    if (e.isObject() && e.size() == 1) {
        for (const auto& kv : e.object()) {
            const std::string& op = kv.first;
            const Json& arg = kv.second;
            if (op.size() < 2 || op[0] != '$') break;
            if (op == "$literal") return arg;
            if (op == "$add" && arg.isArray()) {
                double r = 0;
                for (const auto& a : arg.array())
                    r += exprValue(a, doc).asNumber(0);
                return Json(r);
            }
            if (op == "$subtract" && arg.isArray() && arg.size() == 2)
                return Json(exprValue(arg.array()[0], doc).asNumber(0) -
                            exprValue(arg.array()[1], doc).asNumber(0));
            if (op == "$multiply" && arg.isArray()) {
                double r = 1;
                for (const auto& a : arg.array())
                    r *= exprValue(a, doc).asNumber(1);
                return Json(r);
            }
            if (op == "$divide" && arg.isArray() && arg.size() == 2) {
                double d = exprValue(arg.array()[1], doc).asNumber(0);
                if (d == 0) throw Error(Errc::Invalid, "$divide by zero");
                return Json(exprValue(arg.array()[0], doc).asNumber(0) / d);
            }
            if (op == "$toLower")
                return Json(toLower(exprValue(arg, doc).asString("")));
            if (op == "$toUpper") {
                std::string s = exprValue(arg, doc).asString("");
                std::transform(s.begin(), s.end(), s.begin(),
                               [](unsigned char c) {
                                   return static_cast<char>(std::toupper(c));
                               });
                return Json(s);
            }
            if (op == "$concat" && arg.isArray()) {
                std::string r;
                for (const auto& a : arg.array())
                    r += exprValue(a, doc).asString("");
                return Json(r);
            }
            if (op == "$abs")
                return Json(std::fabs(exprValue(arg, doc).asNumber(0)));
            if (op == "$ceil")
                return Json(std::ceil(exprValue(arg, doc).asNumber(0)));
            if (op == "$floor")
                return Json(std::floor(exprValue(arg, doc).asNumber(0)));
            if (op == "$trunc")
                return Json(std::trunc(exprValue(arg, doc).asNumber(0)));
            if (op == "$sqrt")
                return Json(std::sqrt(exprValue(arg, doc).asNumber(0)));
            if (op == "$exp")
                return Json(std::exp(exprValue(arg, doc).asNumber(0)));
            if (op == "$ln")
                return Json(std::log(exprValue(arg, doc).asNumber(0)));
            if (op == "$log10")
                return Json(std::log10(exprValue(arg, doc).asNumber(0)));
            if (op == "$mod" && arg.isArray() && arg.size() == 2) {
                double d = exprValue(arg.array()[1], doc).asNumber(0);
                if (d == 0) throw Error(Errc::Invalid, "$mod by zero");
                return Json(std::fmod(exprValue(arg.array()[0], doc).asNumber(0), d));
            }
            if (op == "$pow" && arg.isArray() && arg.size() == 2)
                return Json(std::pow(exprValue(arg.array()[0], doc).asNumber(0),
                                     exprValue(arg.array()[1], doc).asNumber(0)));
            if (op == "$log" && arg.isArray() && arg.size() == 2) {
                double b = exprValue(arg.array()[1], doc).asNumber(0);
                if (b <= 0 || b == 1)
                    throw Error(Errc::Invalid, "invalid $log base");
                return Json(std::log(exprValue(arg.array()[0], doc).asNumber(0)) /
                            std::log(b));
            }
            if (op == "$cmp" && arg.isArray() && arg.size() == 2) {
                Json a = exprValue(arg.array()[0], doc);
                Json b = exprValue(arg.array()[1], doc);
                double r;
                if (a.isString() && b.isString()) {
                    int c = a.asString().compare(b.asString());
                    r = c < 0 ? -1.0 : (c > 0 ? 1.0 : 0.0);
                } else {
                    double x = a.asNumber(0);
                    double y = b.asNumber(0);
                    r = x < y ? -1.0 : (x > y ? 1.0 : 0.0);
                }
                return Json(r);
            }
            if (op == "$substr" && arg.isArray() && arg.size() == 3) {
                std::string s = exprValue(arg.array()[0], doc).asString("");
                int64_t pos = exprValue(arg.array()[1], doc).asInt(0);
                int64_t len = exprValue(arg.array()[2], doc).asInt(0);
                if (pos < 0) pos = 0;
                if (pos > static_cast<int64_t>(s.size()))
                    pos = static_cast<int64_t>(s.size());
                if (len < 0) len = 0;
                return Json(s.substr(static_cast<size_t>(pos),
                                     static_cast<size_t>(len)));
            }
            break;
        }
    }
    return e;
}

void accumStep(Accum& a, const Json& expr, const Json& doc) {
    if (a.op == "$sum") {
        a.sum += exprValue(expr, doc).asNumber(0);
    } else if (a.op == "$avg") {
        Json v = exprValue(expr, doc);
        if (!v.isNull()) {
            a.sum += v.asNumber(0);
            a.count += 1;
        }
    } else if (a.op == "$min" || a.op == "$max") {
        Json v = exprValue(expr, doc);
        if (!v.isNull()) {
            double x = v.asNumber(0);
            if (!a.seen) {
                a.minv = a.maxv = x;
                a.seen = true;
            } else if (a.op == "$min") {
                if (x < a.minv) a.minv = x;
            } else if (x > a.maxv) {
                a.maxv = x;
            }
        }
    } else if (a.op == "$push" || a.op == "$addToSet") {
        a.setMode = (a.op == "$addToSet");
        a.values.push_back(exprValue(expr, doc));
    }
}

Json accumResult(const Accum& a) {
    if (a.op == "$sum") return Json(a.sum);
    if (a.op == "$avg") return Json(a.count > 0 ? a.sum / a.count : 0);
    if (a.op == "$min") return Json(a.seen ? a.minv : 0);
    if (a.op == "$max") return Json(a.seen ? a.maxv : 0);
    Json arr = Json::makeArray();
    if (a.setMode) {
        std::set<std::string> seen;
        for (const auto& v : a.values) {
            if (seen.insert(v.dump()).second) arr.push(v);
        }
    } else {
        for (const auto& v : a.values) arr.push(v);
    }
    return arr;
}

std::vector<Json> aggUnwind(const std::vector<Json>& docs, const std::string& path) {
    std::vector<Json> out;
    for (const auto& doc : docs) {
        Json v = doc.getPath(path);
        if (v.isArray()) {
            for (const auto& e : v.array()) {
                Json d = aggDeepCopy(doc);
                d.setPath(path, aggDeepCopy(e));
                out.push_back(d);
            }
        } else if (!v.isNull()) {
            out.push_back(doc);
        }
    }
    return out;
}

bool aggLess(const Json& a, const Json& b) {
    if (a.isString() && b.isString()) return a.asString() < b.asString();
    double x = a.asNumber(0);
    double y = b.asNumber(0);
    return x < y;
}

} // namespace
AccessService::AccessService(std::shared_ptr<db::ItemRepository> items,
                             std::shared_ptr<db::FtsRepository> fts,
                             std::shared_ptr<storage::Storage> storage,
                             std::shared_ptr<crypto::CryptoProvider> crypto)
    : items_(std::move(items)), fts_(std::move(fts)),
      storage_(std::move(storage)), crypto_(std::move(crypto)) {}

void AccessService::setExtractionService(
    std::shared_ptr<ExtractionService> extraction) {
    extraction_ = std::move(extraction);
    if (extraction_ && geo_) extraction_->setGeoLookup(geo_);
}

void AccessService::setArchiveService(
    std::shared_ptr<ArchiveService> archive) {
    archive_ = std::move(archive);
}

Json AccessService::archiveCreate(const AuthContext& ctx,
                                  const std::string& vol,
                                  const std::string& path,
                                  const std::vector<std::string>& uids,
                                  bool verbose, bool compressed) {
    requireVolume(vol);
    for (const auto& uid : uids) {
        Item item = loadItem(vol, uid);
        checkRead(ctx, vol, item);
    }
    if (!archive_) throw Error(Errc::Invalid, "archive service not attached");
    Json report = archive_->create(vol, path, uids, verbose, compressed);
    // export trigger (spec 1.1.3) for each archived item
    for (const auto& uid : uids) {
        try {
            Item item = loadItem(vol, uid);
            fireTrigger("export", vol, item);
        } catch (const Error&) {
        }
    }
    return report;
}

Json AccessService::archiveAdd(const AuthContext& ctx,
                              const std::string& vol,
                              const std::string& path,
                              const std::vector<std::string>& uids,
                              bool verbose, bool compressed) {
    requireVolume(vol);
    for (const auto& uid : uids) {
        Item item = loadItem(vol, uid);
        checkRead(ctx, vol, item);
    }
    if (!archive_) throw Error(Errc::Invalid, "archive service not attached");
    return archive_->add(vol, path, uids, verbose, compressed);
}

Json AccessService::archiveToc(const AuthContext& /*ctx*/,
                              const std::string& path) {
    if (!archive_) throw Error(Errc::Invalid, "archive service not attached");
    return archive_->toc(path);
}

Json AccessService::archiveExtract(const AuthContext& ctx,
                                   const std::string& vol,
                                   const std::string& path,
                                   const std::string& parentUid) {
    requireVolume(vol);
    if (parentUid != "0" && !parentUid.empty()) {
        Item parent = loadItem(vol, parentUid);
        if (!parent.isFolder())
            throw Error(Errc::Invalid, "parent is not a folder");
        checkWrite(ctx, vol, parent);
    }
    if (!archive_) throw Error(Errc::Invalid, "archive service not attached");
    Json report = archive_->extract(vol, path, parentUid);
    // import trigger (spec 1.1.3) for the extracted items
    if (triggers_) {
        Json uids = report.get("uids");
        for (const auto& u : uids.array()) {
            auto opt = items_->getItem(vol, u.asString());
            if (opt) triggers_->fireEvent("import", vol, *opt);
        }
    }
    return report;
}

void AccessService::setTriggerService(
    std::shared_ptr<TriggerService> triggers) {
    triggers_ = std::move(triggers);
}

// Fire an item event at all registered triggers (failures are isolated
// and reported inside the TriggerService; they never fail the operation).
void AccessService::fireTrigger(const std::string& event,
                                 const std::string& vol, const Item& item,
                                 const std::vector<std::string>& keys) {
    if (!triggers_) return;
    triggers_->fireEvent(event, vol, item, keys);
}

Json AccessService::itemTrigger(const AuthContext& ctx,
                                const std::string& vol,
                                const std::string& handler,
                                const std::string& event,
                                const std::string& uid) {
    requireVolume(vol);
    if (!triggers_) {
        Json out = Json::makeObject();
        out.set("fired", 0.0);
        out.set("errors", Json::makeArray());
        return out;
    }
    if (uid.empty())
        return triggers_->fireManual(vol, handler, event, nullptr);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    return triggers_->fireManual(vol, handler, event, &item);
}

Json AccessService::triggersReport() const {
    if (!triggers_) return Json::makeArray();
    return triggers_->triggersReport();
}

void AccessService::setGeoLookup(std::shared_ptr<geo::GeoLookup> geo) {
    // the extraction service reverse-geocodes EXIF GPS into
    // location.city/country: share the lookup
    if (extraction_) extraction_->setGeoLookup(geo);
    geo_ = std::move(geo);
}

bool AccessService::geoResolve(const std::string& city,
                                const std::string& country,
                                geo::Place& out) {
    if (!geo_) return false;
    return geo_->resolve(city, country, out);
}

void AccessService::setThumbService(std::shared_ptr<ThumbService> thumbs) {
    thumbs_ = std::move(thumbs);
}

Json AccessService::itemExtract(const AuthContext& ctx, const std::string& vol,
                                bool all, const std::vector<std::string>& uids) {
    requireVolume(vol);
    if (!ctx.isAdmin)
        throw Error(Errc::Permission, "extraction requires admin");
    if (!extraction_)
        throw Error(Errc::Invalid, "no extraction service configured");
    return extraction_->extractVolumeItems(vol, all, uids);
}

bool AccessService::itemThumb(
    const AuthContext& ctx, const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    if (item.isFolder()) throw Error(Errc::Invalid, "item is a folder");
    if (!thumbs_)
        throw Error(Errc::Invalid, "no thumbnail service configured");
    std::string thumbHash = thumbs_->ensureThumb(vol, item);
    if (thumbHash.empty())
        return false;  // not a decodable image
    int64_t total = storage_->copyTo(vol, thumbHash, sink);
    if (total < 0) throw Error(Errc::Io, "failed to read thumbnail");
    return true;
}

Json AccessService::itemThumbs(const AuthContext& ctx, const std::string& vol,
                               bool all, const std::vector<std::string>& uids) {
    requireVolume(vol);
    if (!ctx.isAdmin)
        throw Error(Errc::Permission, "thumbnails require admin");
    if (!thumbs_)
        throw Error(Errc::Invalid, "no thumbnail service configured");
    return thumbs_->thumbVolumeItems(vol, all, uids);
}
bool AccessService::validVolumeName(const std::string& name) {
    if (name.empty() || name.size() > 64) return false;
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}
bool AccessService::validUid(const std::string& uid) {
    if (uid.size() != 64) return false;
    for (char c : uid)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
std::string AccessService::guessMime(const std::string& name) {
    auto dot = name.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = toLower(name.substr(dot + 1));
    if (ext == "txt" || ext == "text" || ext == "log") return "text/plain";
    if (ext == "html" || ext == "htm") return "text/html";
    if (ext == "css") return "text/css";
    if (ext == "json") return "application/json";
    if (ext == "xml") return "text/xml";
    if (ext == "md") return "text/markdown";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "png") return "image/png";
    if (ext == "gif") return "image/gif";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "pdf") return "application/pdf";
    if (ext == "epub") return "application/epub+zip";
    if (ext == "docx") return "application/vnd.openxmlformats-officedocument"
                               ".wordprocessingml.document";
    if (ext == "docm") return "application/vnd.openxmlformats-officedocument"
                               ".wordprocessingml.document.macroEnabled.12";
    if (ext == "dotx") return "application/vnd.openxmlformats-officedocument"
                               ".wordprocessingml.template";
    if (ext == "xlsx") return "application/vnd.openxmlformats-officedocument"
                               ".spreadsheetml.sheet";
    if (ext == "xlsm") return "application/vnd.openxmlformats-officedocument"
                               ".spreadsheetml.sheet.macroEnabled.12";
    if (ext == "xltx") return "application/vnd.openxmlformats-officedocument"
                               ".spreadsheetml.template";
    if (ext == "pptx") return "application/vnd.openxmlformats-officedocument"
                               ".presentationml.presentation";
    if (ext == "pptm") return "application/vnd.openxmlformats-officedocument"
                               ".presentationml.presentation.macroEnabled.12";
    if (ext == "potx") return "application/vnd.openxmlformats-officedocument"
                               ".presentationml.template";
    if (ext == "odt") return "application/vnd.oasis.opendocument.text";
    if (ext == "ott") return "application/vnd.oasis.opendocument"
                              ".text-template";
    if (ext == "ods") return "application/vnd.oasis.opendocument"
                              ".spreadsheet";
    if (ext == "ots") return "application/vnd.oasis.opendocument"
                              ".spreadsheet-template";
    if (ext == "odp") return "application/vnd.oasis.opendocument"
                              ".presentation";
    if (ext == "otp") return "application/vnd.oasis.opendocument"
                              ".presentation-template";
    if (ext == "odg") return "application/vnd.oasis.opendocument"
                              ".graphics";
    if (ext == "otg") return "application/vnd.oasis.opendocument"
                              ".graphics-template";
    if (ext == "odf") return "application/vnd.oasis.opendocument"
                              ".formula";
    if (ext == "odb") return "application/vnd.oasis.opendocument"
                              ".database";
    if (ext == "zip") return "application/zip";
    if (ext == "gz") return "application/gzip";
    if (ext == "tar") return "application/x-tar";
    if (ext == "mp3") return "audio/mpeg";
    if (ext == "flac") return "audio/flac";
    if (ext == "m4a") return "audio/mp4";
    if (ext == "oga" || ext == "ogg") return "application/ogg";
    if (ext == "ogv") return "video/ogg";
    if (ext == "mp4") return "video/mp4";
    if (ext == "webm") return "video/webm";
    if (ext == "mkv") return "video/x-matroska";
    if (ext == "wav") return "audio/x-wav";
    return "application/octet-stream";
}
std::vector<std::string> AccessService::tokenize(const std::string& text) {
    std::vector<std::string> words;
    std::string cur;
    for (char ch : text) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (std::isalnum(c)) {
            cur += static_cast<char>(std::tolower(c));
        } else if (!cur.empty()) {
            words.push_back(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) words.push_back(cur);
    return words;
}
// ---- authorization ------------------------------------------------------
bool AccessService::matchesMode(const AuthContext& ctx, const Item& item,
                                int64_t wantBits) {
    // Owner bits (0700) for the creating user; group mapping deferred
    // (security plan §8); world bits (07) for everyone else.
    int64_t mode = item.mode();
    bool isOwner = !item.owner().empty() && item.owner() == ctx.username;
    // wantBits are given in the world field (04 read, 02 write); the owner
    // check uses the corresponding owner bits (0400 / 0200).
    int64_t want = isOwner ? (wantBits << 6) : wantBits;
    return (mode & want) != 0;
}
void AccessService::checkRead(const AuthContext& ctx, const std::string& vol,
                              const Item& item) {
    if (ctx.isAdmin) return;
    if (item.owner().empty()) return;  // unowned items are world-readable
    if (matchesMode(ctx, item, 04)) return;
    // volume sharing grant (security plan §8): a "read" (or stronger)
    // grant allows reading items the mode bits would deny
    if (hasGrant(ctx, vol, 04)) return;
    throw Error(Errc::Permission,
                "read denied for user '" + ctx.username + "'");
}
void AccessService::checkWrite(const AuthContext& ctx, const std::string& vol,
                               const Item& item) {
    if (ctx.isAdmin) return;
    if (item.owner().empty()) return;
    if (matchesMode(ctx, item, 02)) return;
    // only a read-write grant allows writing
    if (hasGrant(ctx, vol, 02)) return;
    throw Error(Errc::Permission,
                "write denied for user '" + ctx.username + "'");
}
// A volume sharing grant for the user: read grants satisfy 04 (read)
// requests, read-write grants also satisfy 02 (write) requests.
bool AccessService::hasGrant(const AuthContext& ctx, const std::string& vol,
                             int wantBits) {
    if (ctx.userId == 0) return false;  // ambient/local context: no grants
    int grant = items_->volumeGrant(vol, ctx.userId);
    if (wantBits == 02) return grant >= 2;
    return grant >= 1;
}
// ---- volumes ------------------------------------------------------------
void AccessService::requireVolume(const std::string& name) {
    if (!validVolumeName(name))
        throw Error(Errc::Invalid, "invalid volume name: " + name);
    if (!items_->volumeExists(name))
        throw Error(Errc::NoVolume, "no such volume: " + name);
}
Json AccessService::volumesList() {
    Json out = Json::makeArray();
    for (const auto& v : items_->volumes()) {
        Json info = Json::makeObject();
        info.set("name", v);
        info.set("uid", items_->volumeUid(v));
        info.set("ctime", static_cast<double>(items_->volumeCtime(v)));
        out.push(info);
    }
    return out;
}
Json AccessService::volumeCreate(const AuthContext& ctx,
                                 const std::string& name) {
    if (!validVolumeName(name))
        throw Error(Errc::Invalid, "invalid volume name: " + name);
    if (items_->volumeExists(name))
        throw Error(Errc::Exists, "volume already exists: " + name);
    std::string uid = folderUid(name);
    items_->createVolume(name, uid, nowSec(), ctx.userId);
    Json out = Json::makeObject();
    out.set("name", name);
    out.set("uid", uid);
    out.set("ctime", static_cast<double>(nowSec()));
    return out;
}
bool AccessService::volumeDrop(const AuthContext& ctx, const std::string& name) {
    requireVolume(name);
    if (!ctx.isAdmin && items_->volumeOwner(name) != ctx.userId)
        throw Error(Errc::Permission, "only the owner can drop a volume");
    for (const auto& item : items_->allItems(name, true)) {
        if (!item.isFolder() && !item.hash().empty())
            storage_->remove(name, item.hash());
        fts_->remove(name, item.uid());
    }
    return items_->dropVolume(name);
}
Json AccessService::volumeInfo(const AuthContext& ctx, const std::string& name) {
    (void)ctx;
    requireVolume(name);
    Json out = Json::makeObject();
    out.set("name", name);
    out.set("uid", items_->volumeUid(name));
    out.set("ctime", static_cast<double>(items_->volumeCtime(name)));
    out.set("items", static_cast<double>(items_->countItems(name)));
    out.set("fts_words", static_cast<double>(fts_->wordCount(name)));
    return out;
}

// ---- volume sharing grants (security plan §8, personas P2) -------------

static void requireGrantRight(const AuthContext& ctx, const std::string& /*vol*/,
                               int64_t ownerId) {
    if (ctx.isAdmin) return;
    if (ownerId != ctx.userId)
        throw Error(Errc::Permission,
                    "only the volume owner or an admin can manage grants");
}

Json AccessService::volumeGrantAdd(const AuthContext& ctx,
                                   const std::string& name,
                                   const std::string& username,
                                   bool readWrite) {
    requireVolume(name);
    requireGrantRight(ctx, name, items_->volumeOwner(name));
    if (!users_) throw Error(Errc::Invalid, "user storage not attached");
    auto user = users_->findByName(username);
    if (!user) throw Error(Errc::NotFound, "no such user: " + username);
    if (user->id == items_->volumeOwner(name))
        throw Error(Errc::Invalid, "the volume owner already has full access");
    items_->addGrant(name, user->id, readWrite);
    Json out = Json::makeObject();
    out.set("volume", name);
    out.set("user", username);
    out.set("read_write", readWrite);
    return out;
}

bool AccessService::volumeGrantRevoke(const AuthContext& ctx,
                                      const std::string& name,
                                      const std::string& username) {
    requireVolume(name);
    requireGrantRight(ctx, name, items_->volumeOwner(name));
    if (!users_) throw Error(Errc::Invalid, "user storage not attached");
    auto user = users_->findByName(username);
    if (!user) throw Error(Errc::NotFound, "no such user: " + username);
    return items_->removeGrant(name, user->id);
}

Json AccessService::volumeGrants(const AuthContext& ctx,
                                 const std::string& name) {
    requireVolume(name);
    requireGrantRight(ctx, name, items_->volumeOwner(name));
    auto grants = items_->volumeGrants(name);
    Json out = Json::makeArray();
    for (const auto& kv : grants) {
        Json g = Json::makeObject();
        g.set("user", kv.first);
        g.set("read_write", kv.second);
        out.push(g);
    }
    return out;
}
Json AccessService::volumeIndexAdd(const AuthContext& ctx,
                                    const std::string& vol,
                                    const std::string& key) {
    requireVolume(vol);
    requireGrantRight(ctx, vol, items_->volumeOwner(vol));
    std::string name = items_->createIndex(vol, key);
    Json out = Json::makeObject();
    out.set("key", key);
    out.set("index", name);
    return out;
}

Json AccessService::volumeIndexDrop(const AuthContext& ctx,
                                    const std::string& vol,
                                    const std::string& key) {
    requireVolume(vol);
    requireGrantRight(ctx, vol, items_->volumeOwner(vol));
    if (!items_->dropIndex(vol, key))
        throw Error(Errc::NoEntry, "no such index: " + key);
    return Json(true);
}

Json AccessService::volumeIndexList(const AuthContext& /*ctx*/,
                                     const std::string& vol) {
    requireVolume(vol);
    Json out = Json::makeArray();
    for (const auto& k : items_->listIndexes(vol)) out.push(Json(k));
    return out;
}
Json AccessService::searchSave(const AuthContext& ctx, const std::string& vol,
                               const std::string& name, const Json& query,
                               const std::string& sortKey, bool descending) {
    requireVolume(vol);
    if (name.empty() || name.size() > 128)
        throw Error(Errc::Invalid, "invalid search name");
    if (!query.isObject() && !query.isNull())
        throw Error(Errc::Invalid, "query must be a JSON object");
    if (!items_->saveSearch(vol, ctx.userId, name, query.dump(), sortKey,
                            descending))
        throw Error(Errc::Exists,
                    "search name already saved by another user: " + name);
    Json out = Json::makeObject();
    out.set("name", name);
    out.set("query", query);
    out.set("sort", sortKey);
    out.set("descending", descending);
    return out;
}

bool AccessService::searchDelete(const AuthContext& ctx,
                                 const std::string& vol,
                                 const std::string& name) {
    requireVolume(vol);
    return items_->deleteSearch(vol, ctx.userId, name);
}

Json AccessService::searchList(const AuthContext& /*ctx*/,
                              const std::string& vol) {
    requireVolume(vol);
    Json out = Json::makeArray();
    for (const auto& kv : items_->volumeSearches(vol)) {
        Json e = Json::makeObject();
        e.set("name", kv.first);
        Json q;
        if (Json::parse(kv.second, q)) e.set("query", q);
        out.push(e);
    }
    return out;
}

Json AccessService::searchRun(const AuthContext& ctx, const std::string& vol,
                             const std::string& name, int64_t skip,
                             int64_t limit) {
    requireVolume(vol);
    std::string text = items_->getSearch(vol, ctx.userId, name);
    if (text.empty())
        throw Error(Errc::NoEntry, "no such saved search: " + name);
    Json query;
    if (!Json::parse(text, query))
        throw Error(Errc::Invalid, "corrupt saved search: " + name);
    return itemFind(ctx, vol, query, "", false, skip, limit);
}


// ---- items --------------------------------------------------------------
Item AccessService::loadItem(const std::string& vol, const std::string& uid) {
    if (!validUid(uid)) throw Error(Errc::Invalid, "invalid uid");
    auto item = items_->getItem(vol, uid);
    if (!item) throw Error(Errc::NoEntry, "no such item: " + uid);
    return *item;
}
Json AccessService::itemPut(const AuthContext& ctx, const std::string& vol,
                            const std::string& parentUid,
                            const std::string& name, const uint8_t* data,
                            int64_t size, const std::string& mimeIn) {
    requireVolume(vol);
    if (name.empty() || name == "." || name == "..")
        throw Error(Errc::Invalid, "invalid item name");
    if (parentUid != "0") {
        Item parent = loadItem(vol, parentUid);
        if (!parent.isFolder())
            throw Error(Errc::Invalid, "parent is not a folder");
        checkWrite(ctx, vol, parent);
    }
    // Overwrite handling (version chains): an existing item with the same
    // name in the same parent is superseded by this write. Its revision is
    // moved to trash (recoverable) but stays linked: the new item records
    // "prior" (its predecessor's uid) and the old one "next" (successor).
    std::string priorUid;
    int64_t priorVersion = 0;
    bool superseded = false;
    
    std::string mime = mimeIn.empty() ? guessMime(name) : mimeIn;
    std::string hash = storage_->put(vol, data, size);
    if (hash.empty()) throw Error(Errc::Io, "failed to store content");
    // Item identity is decoupled from the content hash: every write
    // that is not an in-place refresh creates a new item, so identical
    // content may exist as separate items (two empty files, the same
    // PDF under two names). Content storage stays content-addressed;
    // `dup` reports live items sharing a hash.
    std::string uid = itemUid(hash, name, parentUid);
    int64_t version = 1;
    int64_t mtime = nowSec();
    // the live item occupying this name + parent, if any
    std::optional<Item> slot;
    for (const auto& item : items_->allItems(vol, false)) {
        Json m = item.meta();
        if (m.get("name").asString() == name &&
            m.get("parent").asString() == parentUid) {
            slot = item;
            break;
        }
    }
    bool refresh = slot && slot->hash() == hash;
    // Quota: an in-place refresh reuses the item and adds no usage;
    // superseded revisions and fresh writes add their size.
    checkQuota(ctx.username, refresh ? 0 : size);
    if (refresh) {
        // identical content under the same name: refresh the item in
        // place — same uid, version, and metadata (mtime/utime move)
        Json meta2 = slot->meta();
        meta2.set("mtime", static_cast<double>(mtime));
        meta2.set("utime", static_cast<double>(nowSec()));
        Item updated(meta2);
        updated.setUid(slot->uid());
        items_->upsertItem(vol, updated);
        fireTrigger("update", vol, updated);
        indexItemText(vol, updated);
        return updated.meta();
    }
    if (slot) {
        priorUid = slot->uid();
        priorVersion = slot->version();
        superseded = true;
        // move the replaced revision to trash, keeping it addressable
        // (content storage is immutable; only purge removes content)
        Json oldMeta = slot->meta();
        oldMeta.set("deleted", true);
        oldMeta.set("utime", static_cast<double>(nowSec()));
        oldMeta.set("next", uid);
        Item updated(oldMeta);
        updated.setUid(slot->uid());
        updated.setDeleted(true);
        items_->upsertItem(vol, updated);
        fts_->remove(vol, slot->uid());
    }
    if (!priorUid.empty()) version = priorVersion + 1;
    Json meta = Json::makeObject();
    meta.set("uid", uid);
    meta.set("name", name);
    meta.set("parent", parentUid);
    meta.set("type", "node");
    meta.set("size", static_cast<double>(size));
    meta.set("hash", hash);
    meta.set("mime", mime);
    meta.set("mode", 0644);
    meta.set("owner", ctx.username);
    meta.set("version", static_cast<double>(version));
    if (!priorUid.empty()) meta.set("prior", priorUid);
    int64_t t = nowSec();
    meta.set("otime", static_cast<double>(t));
    meta.set("ctime", static_cast<double>(t));
    meta.set("mtime", static_cast<double>(mtime));
    meta.set("utime", static_cast<double>(t));
    meta.set("atime", static_cast<double>(t));
    Item item(meta);
    item.setUid(uid);
    items_->upsertItem(vol, item);
    // on-write extraction trigger (spec handbook 9): merge extractor
    // patches into the freshly stored metadata before indexing
    if (extraction_ && extraction_->extractItem(vol, item) > 0)
        meta = item.meta();
    // on-write thumbnail trigger: store a preview object and set thumb.*
    if (thumbs_) thumbs_->generateThumb(vol, item);
    // generalized trigger system (spec 1.1.3): content finalized
    fireTrigger(superseded ? "update" : "create", vol, item);
    indexItemText(vol, item);
    return item.meta();
}
bool AccessService::itemGetContent(
    const AuthContext& ctx, const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    if (item.isFolder()) throw Error(Errc::Invalid, "item is a folder");
    int64_t total = storage_->copyTo(vol, item.hash(), sink);
    if (total < 0) throw Error(Errc::Io, "failed to read content");
    // open trigger (spec 1.1.3): item has been read
    fireTrigger("open", vol, item);
    Json meta = item.meta();
    int64_t t = nowSec();
    meta.set("atime", static_cast<double>(t));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    return true;
}

Json AccessService::itemPutFolder(const AuthContext& ctx, const std::string& vol,
                                  const std::string& parentUid,
                                  const std::string& name) {
    requireVolume(vol);
    if (name.empty() || name == "." || name == "..")
        throw Error(Errc::Invalid, "invalid folder name");
    if (parentUid != "0") {
        Item parent = loadItem(vol, parentUid);
        if (!parent.isFolder())
            throw Error(Errc::Invalid, "parent is not a folder");
        checkWrite(ctx, vol, parent);
    }
    std::string uid = folderUid(name);
    Json meta = Json::makeObject();
    meta.set("uid", uid);
    meta.set("name", name);
    meta.set("parent", parentUid);
    meta.set("type", "folder");
    meta.set("size", 0);
    meta.set("mode", 0755);
    meta.set("owner", ctx.username);
    int64_t t = nowSec();
    meta.set("ctime", static_cast<double>(t));
    meta.set("mtime", static_cast<double>(t));
    meta.set("utime", static_cast<double>(t));
    meta.set("atime", static_cast<double>(t));
    Item item(meta);
    item.setUid(uid);
    items_->upsertItem(vol, item);
    // mkdir trigger (spec 1.1.3): a new folder was created
    fireTrigger("mkdir", vol, item);
    return meta;
}
bool AccessService::itemGet(const AuthContext& ctx, const std::string& vol,
                            const std::string& uid, const std::string& dstPath) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    if (item.isFolder()) throw Error(Errc::Invalid, "item is a folder");
    std::FILE* f = std::fopen(dstPath.c_str(), "wb");
    if (!f) throw Error(Errc::Io, "cannot open destination: " + dstPath);
    int64_t total = storage_->copyTo(
        vol, item.hash(), [&f](const uint8_t* buf, int64_t n) {
            std::fwrite(buf, 1, static_cast<size_t>(n), f);
        });
    std::fclose(f);
    if (total < 0) throw Error(Errc::Io, "failed to read content");
    Json meta = item.meta();
    int64_t t = nowSec();
    meta.set("atime", static_cast<double>(t));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    return true;
}
Json AccessService::itemMeta(const AuthContext& ctx, const std::string& vol,
                             const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    return item.meta();
}
Json AccessService::itemMetaSet(const AuthContext& ctx, const std::string& vol,
                                const std::string& uid, const Json& patch,
                                const std::vector<std::string>& removeKeys,
                                int64_t expectVersion) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    if (expectVersion > 0 && item.version() != expectVersion)
        throw Error(Errc::Conflict,
                    "stale version " + std::to_string(item.version()) +
                        " (expected " + std::to_string(expectVersion) + ")");
    Json meta = item.meta();
    meta.merge(patch);
    for (const auto& key : removeKeys) meta.removePath(key);
    // resolve location.city to GPS coordinates when a geo lookup is
    // attached (spec quickreference "Location/GPS": mmeta --location.city)
    if (geo_ && meta.contains("location")) {
        Json loc = meta.get("location");
        std::string city = loc.get("city").asString();
        std::string country = loc.get("country").asString();
        if (!city.empty() && loc.get("lat").isNull()) {
            geo::Place place;
            if (geo_->resolve(city, country, place)) {
                loc.set("lat", place.lat);
                loc.set("long", place.lon);
                if (loc.get("country").asString().empty())
                    loc.set("country", place.country);
                meta.set("location", loc);
            }
        }
    }
    // system-controlled keys stay consistent (per spec: ctime/utime/atime are
    // system controlled; mtime/otime may be set by the user)
    meta.set("utime", static_cast<double>(nowSec()));
    meta.set("uid", uid);
    // every meta write is a new revision of the metadata (milestone 7:
    // optimistic concurrency; the number is system-controlled like uid)
    meta.set("version", static_cast<double>(item.version() + 1));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    // meta trigger (spec 1.1.3): metadata was altered; pass the keys
    std::vector<std::string> keys;
    for (const auto& kv : patch.object()) keys.push_back(kv.first);
    fireTrigger("meta", vol, updated, keys);
    indexItemText(vol, updated);
    return meta;
}
namespace {
// uids of a "related" array; empty when the key is absent or not an array.
std::vector<std::string> relatedUids(const Json& meta) {
    std::vector<std::string> out;
    Json rel = meta.get("related");
    if (rel.isArray())
        for (const auto& e : rel.array())
            if (e.isString()) out.push_back(e.asString());
    return out;
}
Json relatedArray(const std::vector<std::string>& uids) {
    Json out = Json::makeArray();
    for (const auto& u : uids) out.push(u);
    return out;
}
}  // namespace
Json AccessService::itemRelate(const AuthContext& ctx, const std::string& vol,
                                const std::string& uid,
                                const std::vector<std::string>& targets) {
    requireVolume(vol);
    if (targets.empty()) throw Error(Errc::Invalid, "no related items given");
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    std::vector<std::string> mine = relatedUids(item.meta());
    // first pass: validate the whole batch so a bad target leaves no
    // partial links behind (atomic on failure)
    std::vector<std::string> linked;  // targets newly linked this call
    std::vector<Item> others;
    for (const auto& t : targets) {
        if (!validUid(t)) throw Error(Errc::Invalid, "invalid uid: " + t);
        if (t == uid) throw Error(Errc::Invalid, "cannot relate an item to itself");
        bool present = std::find(mine.begin(), mine.end(), t) != mine.end() ||
                        std::find(linked.begin(), linked.end(), t) != linked.end();
        if (present) continue;  // symmetric already, or repeated in this call
        Item other = loadItem(vol, t);
        checkWrite(ctx, vol, other);
        linked.push_back(t);
        others.push_back(other);
    }
    if (linked.empty()) return item.meta();
    // second pass: write the symmetric links
    for (size_t i = 0; i < linked.size(); ++i) {
        const Item& other = others[i];
        std::vector<std::string> theirs = relatedUids(other.meta());
        theirs.push_back(uid);
        Json om = other.meta();
        om.set("related", relatedArray(theirs));
        om.set("utime", static_cast<double>(nowSec()));
        om.set("version",
               static_cast<double>(other.version() + 1));
        Item ou(om);
        ou.setUid(linked[i]);
        items_->upsertItem(vol, ou);
        fireTrigger("meta", vol, ou, {"related"});
    }
    for (const auto& t : linked) mine.push_back(t);
    Json meta = item.meta();
    meta.set("related", relatedArray(mine));
    meta.set("utime", static_cast<double>(nowSec()));
    meta.set("version", static_cast<double>(item.version() + 1));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    fireTrigger("meta", vol, updated, {"related"});
    indexItemText(vol, updated);
    return meta;
}
Json AccessService::itemUnrelate(const AuthContext& ctx, const std::string& vol,
                                 const std::string& uid,
                                 const std::vector<std::string>& targets) {
    requireVolume(vol);
    if (targets.empty()) throw Error(Errc::Invalid, "no related items given");
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    std::vector<std::string> mine = relatedUids(item.meta());
    for (const auto& t : targets) {
        if (!validUid(t)) throw Error(Errc::Invalid, "invalid uid: " + t);
        if (std::find(mine.begin(), mine.end(), t) == mine.end())
            throw Error(Errc::NoEntry, "items are not related: " + uid + " " + t);
        Item other = loadItem(vol, t);
        checkWrite(ctx, vol, other);
        std::vector<std::string> theirs = relatedUids(other.meta());
        theirs.erase(std::remove(theirs.begin(), theirs.end(), uid),
                     theirs.end());
        Json om = other.meta();
        if (theirs.empty()) om.remove("related");
        else om.set("related", relatedArray(theirs));
        om.set("utime", static_cast<double>(nowSec()));
        om.set("version", static_cast<double>(other.version() + 1));
        Item ou(om);
        ou.setUid(t);
        items_->upsertItem(vol, ou);
        fireTrigger("meta", vol, ou, {"related"});
        mine.erase(std::remove(mine.begin(), mine.end(), t), mine.end());
    }
    Json meta = item.meta();
    if (mine.empty()) meta.remove("related");
    else meta.set("related", relatedArray(mine));
    meta.set("utime", static_cast<double>(nowSec()));
    meta.set("version", static_cast<double>(item.version() + 1));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    fireTrigger("meta", vol, updated, {"related"});
    indexItemText(vol, updated);
    return meta;
}
Json AccessService::itemRelated(const AuthContext& ctx, const std::string& vol,
                                const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    Json out = Json::makeArray();
    for (const auto& t : relatedUids(item.meta())) {
        auto opt = items_->getItem(vol, t);
        if (!opt) continue;  // purged target: dangling link, skip
        checkRead(ctx, vol, *opt);
        Json meta = opt->meta();
        meta.set("uid", opt->uid());
        out.push(meta);
    }
    return out;
}

namespace {
std::vector<std::string> listUids(const Json& meta) {
    std::vector<std::string> out;
    Json list = meta.get("list");
    if (list.isArray())
        for (const auto& e : list.array())
            if (e.isString()) out.push_back(e.asString());
    return out;
}
}  // namespace

Json AccessService::itemCollect(const AuthContext& ctx,
                                const std::string& vol,
                                const std::string& uid,
                                const std::vector<std::string>& targets) {
    requireVolume(vol);
    if (targets.empty()) throw Error(Errc::Invalid, "no items to collect");
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    std::vector<std::string> list = listUids(item.meta());
    for (const auto& t : targets) {
        if (!validUid(t)) throw Error(Errc::Invalid, "invalid uid: " + t);
        if (t == uid)
            throw Error(Errc::Invalid, "cannot collect an item into itself");
        // the target must exist and be readable
        Item target = loadItem(vol, t);
        checkRead(ctx, vol, target);
        if (std::find(list.begin(), list.end(), t) != list.end())
            continue;  // already a member: keep its position
        list.push_back(t);
    }
    Json meta = item.meta();
    meta.set("list", relatedArray(list));
    meta.set("utime", static_cast<double>(nowSec()));
    meta.set("version", static_cast<double>(item.version() + 1));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    fireTrigger("meta", vol, updated, {"list"});
    indexItemText(vol, updated);
    return meta;
}

Json AccessService::itemUncollect(const AuthContext& ctx,
                                  const std::string& vol,
                                  const std::string& uid,
                                  const std::vector<std::string>& targets) {
    requireVolume(vol);
    if (targets.empty()) throw Error(Errc::Invalid, "no items to uncollect");
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    std::vector<std::string> list = listUids(item.meta());
    for (const auto& t : targets) {
        if (!validUid(t)) throw Error(Errc::Invalid, "invalid uid: " + t);
        if (std::find(list.begin(), list.end(), t) == list.end())
            throw Error(Errc::NoEntry,
                        "not a member of the collection: " + t);
        list.erase(std::remove(list.begin(), list.end(), t), list.end());
    }
    Json meta = item.meta();
    if (list.empty()) meta.remove("list");
    else meta.set("list", relatedArray(list));
    meta.set("utime", static_cast<double>(nowSec()));
    meta.set("version", static_cast<double>(item.version() + 1));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    fireTrigger("meta", vol, updated, {"list"});
    indexItemText(vol, updated);
    return meta;
}

Json AccessService::itemCollection(const AuthContext& ctx,
                                   const std::string& vol,
                                   const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    Json out = Json::makeArray();
    for (const auto& t : listUids(item.meta())) {
        auto opt = items_->getItem(vol, t);
        if (!opt || opt->deleted()) continue;  // purged or trashed
        checkRead(ctx, vol, *opt);
        Json meta = opt->meta();
        meta.set("uid", opt->uid());
        out.push(meta);
    }
    return out;
}
Json AccessService::itemList(const AuthContext& ctx, const std::string& vol,
                             const std::string& parentUid) {
    requireVolume(vol);
    Json out = Json::makeArray();
    for (const auto& item : items_->allItems(vol, false)) {
        if (item.parent() != parentUid) continue;
        checkRead(ctx, vol, item);
        Json meta = item.meta();
        meta.set("uid", item.uid());
        out.push(meta);
    }
    return out;
}
// Rewrite {"location": {"city": ..., "dist": ...}} (and the
// "location.lat": {"$near": ...} form passes through unchanged) into a
// $near query on coordinates. Returns the input unchanged when no geo
// lookup is attached or the query has no location clause.
Json AccessService::expandLocationQuery(const Json& query) const {
    if (query.isNull() || !query.isObject() || !geo_) return query;
    Json out = query;
    Json loc = out.get("location");
    if (loc.isObject()) {
        std::string city = loc.get("city").asString();
        std::string country = loc.get("country").asString();
        if (!city.empty()) {
            geo::Place place;
            if (geo_->resolve(city, country, place)) {
                double dist = loc.get("dist").asNumber(10000);
                Json near = Json::makeObject();
                Json coord = Json::makeObject();
                coord.set("lat", place.lat);
                coord.set("long", place.lon);
                coord.set("dist", dist);
                near.set("$near", coord);
                out.set("location.lat", near);
                out.remove("location");
            }
        }
    }
    return out;
}

Json AccessService::itemFind(const AuthContext& ctx, const std::string& vol,
                             const Json& query, const std::string& sortKey,
                             bool descending, int64_t skip, int64_t limit) {
    requireVolume(vol);
    Json matchQuery = aggDeepCopy(query);
    std::vector<std::string> distinctKeys;
    if (query.isObject()) {
        for (const auto& kv : query.object()) {
            if (kv.second.isObject() && kv.second.contains("$distinct")) {
                distinctKeys.push_back(kv.first);
                Json cond = aggDeepCopy(kv.second);
                cond.remove("$distinct");
                if (cond.size() == 0)
                    matchQuery.remove(kv.first);
                else
                    matchQuery.set(kv.first, cond);
            }
        }
    }
    Query q(expandLocationQuery(matchQuery));
    std::vector<Json> hits;
    // Per-key index fast path (personas P2 13): a single-key equality
    // query on an indexed key skips the full-volume scan.
    std::optional<std::vector<Item>> candidates;
    if (query.isObject() && query.size() == 1) {
        const auto& kv = *query.object().begin();
        if (!kv.second.isObject()) {
            std::string val = kv.second.isString()
                                  ? kv.second.asString()
                                  : kv.second.dump();
            candidates = items_->itemsByKey(vol, kv.first, val);
        }
    }
    if (candidates) {
        for (const auto& item : *candidates) {
            if (item.deleted()) continue;
            try {
                if (!q.matches(item.meta())) continue;
            } catch (const Error&) {
                throw;
            }
            checkRead(ctx, vol, item);
            Json meta = item.meta();
            meta.set("uid", item.uid());
            hits.push_back(meta);
        }
    } else {
        for (const auto& item : items_->allItems(vol, false)) {
            try {
                if (!q.matches(item.meta())) continue;
            } catch (const Error&) {
                throw;
            }
            checkRead(ctx, vol, item);
            Json meta = item.meta();
            meta.set("uid", item.uid());
            hits.push_back(meta);
        }
    }
    if (!distinctKeys.empty()) {
        const std::string& key = distinctKeys.front();
        std::map<std::string, Json> vals;
        std::map<std::string, int64_t> counts;
        for (const auto& h : hits) {
            Json v = h.getPath(key);
            std::vector<Json> elems;
            if (v.isArray())
                elems = v.array();
            else if (!v.isNull())
                elems.push_back(v);
            for (const auto& e : elems) {
                std::string id = e.dump();
                if (vals.count(id) == 0) vals[id] = e;
                ++counts[id];
            }
        }
        std::vector<std::pair<Json, int64_t>> rows;
        for (const auto& kv : vals)
            rows.emplace_back(kv.second, counts[kv.first]);
        std::stable_sort(rows.begin(), rows.end(),
                         [](const std::pair<Json, int64_t>& a,
                            const std::pair<Json, int64_t>& b) {
                             if (a.second != b.second) return a.second > b.second;
                             return a.first.dump() < b.first.dump();
                         });
        Json out = Json::makeArray();
        for (const auto& r : rows) {
            Json row = Json::makeObject();
            row.set(key, r.first);
            row.set("count", static_cast<double>(r.second));
            out.push(row);
        }
        return out;
    }
    if (!sortKey.empty()) {
        std::stable_sort(hits.begin(), hits.end(),
                         [sortKey, descending](const Json& a, const Json& b) {
                             Json x = a.getPath(sortKey);
                             Json y = b.getPath(sortKey);
                             double xa = x.isNumber() ? x.asNumber() : 0;
                             double ya = y.isNumber() ? y.asNumber() : 0;
                             bool less;
                             if (x.isString() && y.isString()) {
                                 less = x.asString() < y.asString();
                             } else {
                                 less = xa < ya;
                             }
                             return descending ? !less && !(xa == ya && x == y)
                                               : less;
                         });
    }
    Json out = Json::makeArray();
    int64_t skipped = 0;
    int64_t taken = 0;
    for (const auto& h : hits) {
        if (skipped < skip) {
            ++skipped;
            continue;
        }
        if (limit >= 0 && taken >= limit) break;
        out.push(h);
        ++taken;
    }
    return out;
}
Json AccessService::itemFullTextSearch(const AuthContext& ctx,
                                       const std::string& vol,
                                       const std::string& term) {
    requireVolume(vol);
    std::vector<std::string> words = tokenize(term);
    if (words.empty()) return Json::makeArray();
    std::set<std::string> uids;
    for (const auto& w : words) {
        for (const auto& uid : fts_->find(vol, w)) uids.insert(uid);
    }
    Json out = Json::makeArray();
    for (const auto& uid : uids) {
        auto item = items_->getItem(vol, uid);
        if (!item || item->deleted()) continue;
        checkRead(ctx, vol, *item);
        Json meta = item->meta();
        meta.set("uid", uid);
        out.push(meta);
    }
    return out;
}
bool AccessService::itemRm(const AuthContext& ctx, const std::string& vol,
                           const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    if (item.isFolder() && items_->countItems(vol) > 0) {
        // refuse removing a non-empty folder only if it has children
        for (const auto& c : items_->allItems(vol, false))
            if (c.parent() == uid)
                throw Error(Errc::Invalid, "folder not empty");
    }
    Json meta = item.meta();
    meta.set("deleted", true);
    meta.set("utime", static_cast<double>(nowSec()));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    // delete trigger (spec 1.1.3): item moved to trash
    fireTrigger("delete", vol, updated);
    fts_->remove(vol, uid);
    return true;
}
bool AccessService::itemUndelete(const AuthContext& ctx, const std::string& vol,
                                 const std::string& uid) {
    requireVolume(vol);
    auto opt = items_->getItem(vol, uid);
    if (!opt) throw Error(Errc::NoEntry, "no such item: " + uid);
    Item item = *opt;
    checkWrite(ctx, vol, item);
    Json meta = item.meta();
    meta.remove("deleted");
    meta.set("utime", static_cast<double>(nowSec()));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    // undelete trigger (spec 1.1.3): item restored from trash
    fireTrigger("undelete", vol, updated);
    indexItemText(vol, updated);
    return true;
}
bool AccessService::itemPurge(const AuthContext& ctx, const std::string& vol,
                              const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    // purge trigger (spec 1.1.3): item discharged entirely
    fireTrigger("purge", vol, item);
    // related items (milestone 7): drop links pointing at the purged
    // item so no dangling uids remain in the volume
    for (const auto& other : items_->allItems(vol, true)) {
        if (other.uid() == uid) continue;
        std::vector<std::string> rel = relatedUids(other.meta());
        if (std::find(rel.begin(), rel.end(), uid) == rel.end()) continue;
        rel.erase(std::remove(rel.begin(), rel.end(), uid), rel.end());
        Json m = other.meta();
        if (rel.empty()) m.remove("related");
        else m.set("related", relatedArray(rel));
        m.set("utime", static_cast<double>(nowSec()));
        Item updated(m);
        updated.setUid(other.uid());
        items_->upsertItem(vol, updated);
    }
    // version chains: splice neighbors around the purged revision so the
    // chain stays navigable (the purged content is gone for good)
    std::string prior = item.meta().get("prior").asString("");
    std::string next = item.meta().get("next").asString("");
    if (validUid(next)) {
        auto succ = items_->getItem(vol, next);
        if (succ) {
            Json m = succ->meta();
            if (validUid(prior)) m.set("prior", prior);
            else m.remove("prior");
            Item updated(m);
            updated.setUid(next);
            items_->upsertItem(vol, updated);
        }
    }
    if (validUid(prior)) {
        auto pred = items_->getItem(vol, prior);
        if (pred) {
            Json m = pred->meta();
            if (validUid(next)) m.set("next", next);
            else m.remove("next");
            Item updated(m);
            updated.setUid(prior);
            items_->upsertItem(vol, updated);
        }
    }
    if (!item.isFolder() && !item.hash().empty())
        storage_->remove(vol, item.hash());
    fts_->remove(vol, uid);
    items_->removeItem(vol, uid);
    return true;
}
Json AccessService::itemTrash(const AuthContext& ctx, const std::string& vol) {
    requireVolume(vol);
    Json out = Json::makeArray();
    for (const auto& item : items_->allItems(vol, true)) {
        if (!item.deleted()) continue;
        checkRead(ctx, vol, item);
        Json meta = item.meta();
        meta.set("uid", item.uid());
        out.push(meta);
    }
    return out;
}
Json AccessService::itemCopy(const AuthContext& ctx, const std::string& vol,
                             const std::string& uid, const std::string& newName,
                             const std::string& newParentUid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    Json meta = item.meta();
    std::string parent = newParentUid.empty() ? item.parent() : newParentUid;
    if (item.isFolder()) {
        return itemPutFolder(ctx, vol, parent, newName);
    }
    std::vector<uint8_t> data = storage_->readAll(vol, item.hash());
    return itemPut(ctx, vol, parent, newName, data.data(),
                   static_cast<int64_t>(data.size()), item.mime());
}
Json AccessService::itemDuplicates(const AuthContext& ctx,
                                    const std::string& vol) {
    requireVolume(vol);
    std::map<std::string, std::vector<std::string>> byHash;
    for (const auto& item : items_->allItems(vol, false)) {
        if (item.isFolder() || item.hash().empty()) continue;
        checkRead(ctx, vol, item);
        byHash[item.hash()].push_back(item.name());
    }
    Json out = Json::makeArray();
    for (const auto& kv : byHash) {
        if (kv.second.size() < 2) continue;
        Json dup = Json::makeObject();
        dup.set("hash", kv.first);
        Json names = Json::makeArray();
        for (const auto& n : kv.second) names.push(n);
        dup.set("items", names);
        out.push(dup);
    }
    return out;
}
Json AccessService::itemHistogram(const AuthContext& ctx, const std::string& vol,
                                  const std::string& key, double rangeStart,
                                  double rangeEnd, int64_t buckets) {
    requireVolume(vol);
    if (buckets <= 0) buckets = 10;
    if (rangeEnd <= rangeStart) {
        // no explicit range: use the data's own min/max so every value
        // lands in a bucket (mfind -H key: / hist key pick a sensible range)
        bool any = false;
        for (const auto& item : items_->allItems(vol, false)) {
            checkRead(ctx, vol, item);
            Json v = item.meta().getPath(key);
            if (v.isNull() || v.isString()) continue;
            double x = v.asNumber();
            if (!any) {
                rangeStart = rangeEnd = x;
                any = true;
            } else {
                rangeStart = std::min(rangeStart, x);
                rangeEnd = std::max(rangeEnd, x);
            }
        }
        if (!any)
            rangeStart = rangeEnd = 0;  // nothing numeric: empty buckets
        if (rangeEnd <= rangeStart)
            rangeEnd = rangeStart + 1;  // single distinct value: unit window
    }
    double width = (rangeEnd - rangeStart) / static_cast<double>(buckets);
    std::vector<int64_t> counts(static_cast<size_t>(buckets), 0);
    std::map<std::string, int64_t> valueCounts;
    for (const auto& item : items_->allItems(vol, false)) {
        checkRead(ctx, vol, item);
        Json v = item.meta().getPath(key);
        if (v.isNull()) continue;
        if (v.isString()) {
            ++valueCounts[v.asString()];
            continue;
        }
        double x = v.asNumber();
        if (x < rangeStart || x > rangeEnd) continue;
        double pos = (x - rangeStart) / width;
        size_t idx = static_cast<size_t>(pos);
        if (idx >= counts.size()) idx = counts.size() - 1;
        ++counts[idx];
    }
    Json out = Json::makeObject();
    if (!valueCounts.empty()) {
        Json values = Json::makeArray();
        for (const auto& kv : valueCounts) {
            Json e = Json::makeObject();
            e.set("value", kv.first);
            e.set("count", static_cast<double>(kv.second));
            values.push(e);
        }
        out.set("values", values);
    } else {
        Json bars = Json::makeArray();
        for (size_t i = 0; i < counts.size(); ++i) {
            Json b = Json::makeObject();
            b.set("from", rangeStart + width * static_cast<double>(i));
            b.set("to", rangeStart + width * static_cast<double>(i + 1));
            b.set("count", static_cast<double>(counts[i]));
            bars.push(b);
        }
        out.set("buckets", bars);
    }
    return out;
}
Json AccessService::itemAggregate(const AuthContext& ctx,
                                   const std::string& vol,
                                   const Json& pipeline) {
    requireVolume(vol);
    if (!pipeline.isArray())
        throw Error(Errc::Invalid, "pipeline must be an array of stages");
    std::vector<Json> docs;
    bool matched = false;
    for (const auto& item : items_->allItems(vol, false)) {
        Json meta = aggDeepCopy(item.meta());
        meta.set("uid", item.uid());
        docs.push_back(meta);
    }
    for (const auto& stage : pipeline.array()) {
        if (!stage.isObject() || stage.size() != 1)
            throw Error(Errc::Invalid,
                         "each pipeline stage must be a single-key object");
        const std::string& name = stage.object().begin()->first;
        const Json& arg = stage.object().begin()->second;
        if (name == "$match") {
            Query q(expandLocationQuery(arg));
            std::vector<Json> kept;
            for (const auto& d : docs)
                if (q.matches(d)) kept.push_back(d);
            docs = std::move(kept);
            matched = true;
        } else if (name == "$project") {
            std::vector<Json> out;
            for (const auto& d : docs) {
                Json p = Json::makeObject();
                for (const auto& kv : arg.object()) {
                    if (kv.first == "_id") continue;
                    if (kv.second.isBool()) {
                        if (kv.second.asBool(false)) {
                            Json v = d.getPath(kv.first);
                            if (!v.isNull()) p.setPath(kv.first, v);
                        }
                    } else {
                        p.setPath(kv.first, exprValue(kv.second, d));
                    }
                }
                if (!arg.contains("_id")) p.set("_id", d.get("uid"));
                out.push_back(p);
            }
            docs = std::move(out);
        } else if (name == "$unwind") {
            std::string path = arg.isString() ? arg.asString() : "";
            if (path.size() < 2 || path[0] != '$')
                throw Error(Errc::Invalid, "$unwind needs a \"$path\"");
            docs = aggUnwind(docs, path.substr(1));
        } else if (name == "$group") {
            if (!arg.isObject() || !arg.contains("_id"))
                throw Error(Errc::Invalid, "$group needs an _id");
            Json idExpr = arg.get("_id");
            std::map<std::string, std::vector<Accum>> groups;
            std::map<std::string, Json> groupIds;
            std::map<std::string, size_t> fieldIndex;
            for (const auto& kv : arg.object()) {
                if (kv.first == "_id") continue;
                if (!kv.second.isObject() || kv.second.size() != 1 ||
                    kv.second.object().begin()->first.size() < 2 ||
                    kv.second.object().begin()->first[0] != '$')
                    throw Error(Errc::Invalid,
                                "accumulator must be { $op: expr }");
                static const std::set<std::string> kAccums = {
                    "$sum", "$avg", "$min", "$max", "$push", "$addToSet"};
                if (!kAccums.count(kv.second.object().begin()->first))
                    throw Error(Errc::Invalid,
                                "unknown accumulator: " +
                                    kv.second.object().begin()->first);
            }
            size_t nFields = 0;
            for (const auto& kv : arg.object()) {
                if (kv.first == "_id") continue;
                fieldIndex[kv.first] = nFields++;
            }
            for (const auto& d : docs) {
                bool nullId = idExpr.isNull();
                Json idv =
                    !nullId && idExpr.isString() && !idExpr.asString().empty() &&
                            idExpr.asString()[0] == '$'
                        ? d.getPath(idExpr.asString().substr(1))
                        : (nullId ? Json("") : exprValue(idExpr, d));
                if (idv.isNull()) continue;
                std::string key =
                    nullId ? std::string("\0null") : idv.dump();
                if (nullId) idv = Json();
                auto& accums = groups[key];
                if (accums.empty()) {
                    accums.resize(nFields);
                    for (const auto& kv : arg.object()) {
                        if (kv.first == "_id") continue;
                        accums[fieldIndex[kv.first]].op =
                            kv.second.object().begin()->first;
                    }
                    groupIds[key] = idv;
                }
                for (const auto& kv : arg.object()) {
                    if (kv.first == "_id") continue;
                    accumStep(accums[fieldIndex[kv.first]],
                              kv.second.object().begin()->second, d);
                }
            }
            std::vector<Json> out;
            for (const auto& kv : groups) {
                Json g = Json::makeObject();
                Json gid = groupIds[kv.first];
                if (kv.first == "\0null") gid = Json();
                g.set("_id", gid);
                for (const auto& f : fieldIndex)
                    g.set(f.first, accumResult(kv.second[f.second]));
                out.push_back(g);
            }
            docs = std::move(out);
        } else if (name == "$sort") {
            for (const auto& kv : arg.object()) {
                int dir = kv.second.asInt(1) >= 0 ? 1 : -1;
                const std::string& key = kv.first;
                std::stable_sort(
                    docs.begin(), docs.end(),
                    [key, dir](const Json& a, const Json& b) {
                        Json x = a.getPath(key);
                        Json y = b.getPath(key);
                        bool less = aggLess(x, y);
                        return dir < 0 ? !less && x != y : less;
                    });
            }
        } else if (name == "$limit") {
            int64_t n = arg.asInt(0);
            if (n < 0) n = 0;
            if (static_cast<int64_t>(docs.size()) > n)
                docs.resize(static_cast<size_t>(n));
        } else if (name == "$skip") {
            int64_t n = arg.asInt(0);
            if (n > 0)
                docs.erase(docs.begin(),
                           docs.begin() +
                               static_cast<std::ptrdiff_t>(
                                   std::min<size_t>(static_cast<size_t>(n),
                                                    docs.size())));
        } else if (name == "$sample") {
            int64_t n = arg.asInt(0);
            if (n >= 0 && static_cast<int64_t>(docs.size()) > n) {
                std::mt19937_64 rng(static_cast<uint64_t>(::time(nullptr)) ^
                                    docs.size());
                std::shuffle(docs.begin(), docs.end(), rng);
                docs.resize(static_cast<size_t>(n));
            }
        } else {
            throw Error(Errc::Invalid, "unknown pipeline stage: " + name);
        }
    }
    if (!matched) {
        std::set<std::string> visible;
        for (const auto& item : items_->allItems(vol, false)) {
            checkRead(ctx, vol, item);
            visible.insert(item.uid());
        }
        std::set<std::string> outUids;
        std::vector<Json> out;
        for (auto& d : docs) {
            if (d.contains("uid")) {
                const std::string uid = d.get("uid").asString();
                if (visible.count(uid) == 0) continue;
                if (!outUids.insert(uid).second) continue;
                d.remove("uid");
            }
            out.push_back(d);
        }
        docs = std::move(out);
    } else {
        for (auto& d : docs)
            if (d.contains("uid")) d.remove("uid");
    }
    Json out = Json::makeArray();
    for (const auto& d : docs) out.push(d);
    return out;
}
Json AccessService::itemRename(const AuthContext& ctx, const std::string& vol,
                               const std::string& uid,
                               const std::string& newName) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    if (newName.empty() || newName == "." || newName == "..")
        throw Error(Errc::Invalid, "invalid name");
    Json meta = item.meta();
    meta.set("name", newName);
    meta.set("utime", static_cast<double>(nowSec()));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    return meta;
}
Json AccessService::itemMove(const AuthContext& ctx, const std::string& vol,
                             const std::string& uid,
                             const std::string& newParentUid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    if (newParentUid != "0") {
        Item parent = loadItem(vol, newParentUid);
        if (!parent.isFolder())
            throw Error(Errc::Invalid, "target parent is not a folder");
        checkWrite(ctx, vol, parent);
    }
    Json meta = item.meta();
    meta.set("parent", newParentUid);
    meta.set("utime", static_cast<double>(nowSec()));
    Item updated(meta);
    updated.setUid(uid);
    items_->upsertItem(vol, updated);
    return meta;
}

// Version chains (docs/personas.md P1 #8): every overwrite of a name
// links the new revision to its predecessor via "prior" (and the old one
// to its successor via "next"). All revisions stay content-addressable;
// only "purge" removes content. This walks the chain from any revision:
// forward to the head via "next", then back to the oldest via "prior",
// returning an array of per-revision metadata, newest first.
Json AccessService::itemVersions(const AuthContext& ctx, const std::string& vol,
                                 const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkRead(ctx, vol, item);
    // forward to the head revision (cycle-safe, tolerant of purged
    // revisions: the head only advances to items that still exist)
    std::set<std::string> seen;
    std::string cur = uid;
    std::string head = uid;
    while (validUid(cur)) {
        if (!seen.insert(cur).second) break;
        auto it = items_->getItem(vol, cur);
        if (!it) break;
        head = cur;
        std::string next = it->meta().get("next").asString("");
        if (!validUid(next) || next == cur) break;
        cur = next;
    }
    // collect the chain from head down to the oldest revision
    std::vector<Json> revs;
    cur = head;
    seen.clear();
    while (validUid(cur) && seen.insert(cur).second) {
        auto it = items_->getItem(vol, cur);
        if (!it) break;
        checkRead(ctx, vol, *it);
        Json meta = it->meta();
        meta.set("uid", cur);
        revs.push_back(meta);
        std::string prior = it->meta().get("prior").asString("");
        if (!validUid(prior)) break;
        cur = prior;
    }
    Json out = Json::makeArray();
    for (const auto& r : revs) out.push(r);
    return out;
}
// ---- per-user quota / space accounting (personas P2) ---------------------

void AccessService::setUserRepository(
    std::shared_ptr<db::UserRepository> users) {
    users_ = std::move(users);
}

// Sum live content bytes owned by a user across all volumes. Content-addressed
// storage dedups by hash, so identical re-writes refresh in place and do not
// grow usage; distinct versions count once each until purged.
int64_t AccessService::userUsage(const std::string& username,
                                 int64_t* itemCount) {
    int64_t total = 0;
    int64_t count = 0;
    for (const auto& vol : items_->volumes()) {
        for (const auto& item : items_->allItems(vol, false)) {
            if (item.owner() != username || item.isFolder()) continue;
            total += item.size();
            ++count;
        }
    }
    if (itemCount) *itemCount = count;
    return total;
}

void AccessService::checkQuota(const std::string& username,
                               int64_t addBytes) {
    if (!users_ || addBytes <= 0) return;
    auto user = users_->findByName(username);
    if (!user || user->quota < 0) return;
    int64_t used = userUsage(username, nullptr);
    if (used + addBytes > user->quota)
        throw Error(Errc::TooLarge,
                    "quota exceeded for " + username + ": " +
                        std::to_string(used) + " + " +
                        std::to_string(addBytes) + " > " +
                        std::to_string(user->quota) + " bytes");
}

Json AccessService::userQuota(const AuthContext& ctx,
                              const std::string& username) {
    if (!users_)
        throw Error(Errc::Invalid, "user storage not attached");
    std::string who = username.empty() ? ctx.username : username;
    if (who != ctx.username && !ctx.isAdmin)
        throw Error(Errc::Permission,
                    "only admins can query other users' quota");
    auto user = users_->findByName(who);
    int64_t quota = user ? user->quota : -1;  // unknown users: unlimited
    int64_t count = 0;
    int64_t used = userUsage(who, &count);
    Json out = Json::makeObject();
    out.set("user", who);
    out.set("quota", static_cast<double>(quota));
    out.set("usage", static_cast<double>(used));
    out.set("available",
            static_cast<double>(quota < 0 ? -1 : quota - used));
    out.set("items", static_cast<double>(count));
    return out;
}

Json AccessService::userQuotaSet(const AuthContext& ctx,
                                 const std::string& username, int64_t quota) {
    if (!ctx.isAdmin)
        throw Error(Errc::Permission, "only admins can set quotas");
    if (!users_)
        throw Error(Errc::Invalid, "user storage not attached");
    auto user = users_->findByName(username);
    if (!user) throw Error(Errc::NotFound, "no such user: " + username);
    users_->setQuota(user->id, quota);
    return userQuota(ctx, username);
}

// ---- maintenance --------------------------------------------------------
Json AccessService::fsck(const AuthContext& ctx, const std::string& vol,
                         const std::vector<std::string>& passesIn) {
    (void)ctx;
    requireVolume(vol);
    std::set<std::string> passes;
    for (const auto& p : passesIn) passes.insert(p);
    bool doData = passes.empty() || passes.count("data");
    bool doMetadata = passes.empty() || passes.count("metadata");
    bool doHash = passes.empty() || passes.count("hash");
    bool doOrphan = passes.empty() || passes.count("orphan");
    Json report = Json::makeObject();
    report.set("volume", vol);
    int64_t errors = 0;
    auto all = items_->allItems(vol, true);
    std::set<std::string> referenced;
    if (doOrphan) {
        // Every object the metadata still points at: item content (live
        // and trashed items stay addressable until purged) and thumbnails.
        for (const auto& item : all) {
            if (!item.hash().empty()) referenced.insert(item.hash());
            std::string thumb =
                item.meta().getPath("thumb.hash").asString("");
            if (!thumb.empty()) referenced.insert(thumb);
        }
    }
    for (const auto& item : all) {
        if (item.isFolder()) continue;
        if (doData) {
            if (!item.hash().empty() &&
                !storage_->exists(vol, item.hash())) {
                Json e = Json::makeObject();
                e.set("pass", "data");
                e.set("uid", item.uid());
                e.set("error", "content object missing");
                if (report.contains("errors"))
                    report.get("errors").push(e);
                else {
                    Json arr = Json::makeArray();
                    arr.push(e);
                    report.set("errors", arr);
                }
                ++errors;
            }
        }
        if (doHash && crypto_ && !item.hash().empty() &&
            storage_->exists(vol, item.hash())) {
            auto content = storage_->readAll(vol, item.hash());
            std::string actual =
                crypto_->sha256Hex(content.data(), content.size());
            if (actual != item.hash()) {
                Json e = Json::makeObject();
                e.set("pass", "hash");
                e.set("uid", item.uid());
                e.set("error", "content hash mismatch");
                if (report.contains("errors"))
                    report.get("errors").push(e);
                else {
                    Json arr = Json::makeArray();
                    arr.push(e);
                    report.set("errors", arr);
                }
                ++errors;
            }
        }
        if (doMetadata) {
            if (item.name().empty()) {
                ++errors;
            }
        }
    }
    if (doOrphan) {
        for (const auto& hash : storage_->list(vol)) {
            if (referenced.count(hash)) continue;
            Json e = Json::makeObject();
            e.set("pass", "orphan");
            e.set("uid", hash);
            e.set("error", "content object without metadata reference");
            if (report.contains("errors"))
                report.get("errors").push(e);
            else {
                Json arr = Json::makeArray();
                arr.push(e);
                report.set("errors", arr);
            }
            ++errors;
        }
    }
    report.set("error_count", static_cast<double>(errors));
    report.set("item_count", static_cast<double>(all.size()));
    return report;
}
Json AccessService::fsinfo(const AuthContext& ctx, const std::string& vol) {
    requireVolume(vol);
    Json out = volumeInfo(ctx, vol);
    int64_t totalSize = 0;
    int64_t folders = 0;
    for (const auto& item : items_->allItems(vol, false)) {
        totalSize += item.size();
        if (item.isFolder()) ++folders;
    }
    out.set("total_size", static_cast<double>(totalSize));
    out.set("folders", static_cast<double>(folders));
    return out;
}
Json AccessService::statfs(const AuthContext& ctx, const std::string& vol) {
    requireVolume(vol);
    Json out = fsinfo(ctx, vol);
    return out;
}
// ---- internal -----------------------------------------------------------
void AccessService::setTextProvider(
    std::shared_ptr<extract::TextProvider> tp) {
    textProvider_ = std::move(tp);
}

void AccessService::setSemanticsProvider(
    std::shared_ptr<extract::SemanticsProvider> sp) {
    semanticsProvider_ = std::move(sp);
}

void AccessService::setBuiltinSemanticsProvider(
    std::shared_ptr<extract::SemanticsProvider> sp) {
    builtinSemanticsProvider_ = std::move(sp);
}

Json AccessService::itemAnalyze(const AuthContext& ctx,
                                const std::string& vol,
                                const std::string& uid) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    if (item.isFolder() || item.deleted())
        throw Error(Errc::Invalid, "folders cannot be analyzed");
    const extract::SemanticsProvider* sp = nullptr;
    if (semanticsProvider_ && semanticsProvider_->applies(item.mime()))
        sp = semanticsProvider_.get();
    else if (builtinSemanticsProvider_ &&
             builtinSemanticsProvider_->applies(item.mime()))
        sp = builtinSemanticsProvider_.get();
    if (!sp)
        throw Error(Errc::Invalid,
                    "no semantics provider for " + item.mime());
    std::vector<uint8_t> data = storage_->readAll(vol, item.hash());
    Json result = sp->analyze(data.data(), data.size(), item.mime());
    if (!result.isObject() || result.object().empty())
        throw Error(Errc::Invalid, "analysis produced no semantics");
    Json patch = Json::makeObject();
    Json sem = Json::makeObject();
    Json existing = item.meta().get("semantics");
    if (existing.isObject()) sem = existing;
    for (const auto& kv : result.object())
        sem.set(kv.first, kv.second);
    patch.set("semantics", sem);
    return itemMetaSet(ctx, vol, uid, patch, {});
}

void AccessService::setCitationProvider(
    std::shared_ptr<extract::CitationProvider> cp) {
    citationProvider_ = std::move(cp);
}

Json AccessService::itemCite(const AuthContext& ctx,
                             const std::string& vol,
                             const std::string& uid,
                             const std::string& identifier) {
    requireVolume(vol);
    Item item = loadItem(vol, uid);
    checkWrite(ctx, vol, item);
    if (identifier.empty())
        throw Error(Errc::Invalid, "empty identifier");
    if (!citationProvider_)
        throw Error(Errc::Invalid, "no citation provider configured");
    Json result = citationProvider_->resolve(identifier);
    if (!result.isObject() || result.object().empty())
        throw Error(Errc::NoEntry, "identifier not resolved: " + identifier);
    Json patch = Json::makeObject();
    Json cite = Json::makeObject();
    Json existing = item.meta().get("citation");
    if (existing.isObject()) cite = existing;
    for (const auto& kv : result.object())
        cite.set(kv.first, kv.second);
    patch.set("citation", cite);
    return itemMetaSet(ctx, vol, uid, patch, {});
}

Json AccessService::itemExportCitation(const AuthContext& ctx,
                                       const std::string& vol,
                                       const std::vector<std::string>& uids,
                                       const std::string& format) {
    requireVolume(vol);
    if (uids.empty()) throw Error(Errc::Invalid, "no items given");
    if (format != "csl" && format != "bibtex")
        throw Error(Errc::Invalid,
                    "unknown citation format: " + format +
                        " (expected csl or bibtex)");
    // validate the whole batch before emitting (atomic on failure)
    std::vector<Item> items;
    for (const auto& uid : uids) {
        Item item = loadItem(vol, uid);
        checkRead(ctx, vol, item);
        items.push_back(item);
    }
    std::string output;
    if (format == "csl") {
        Json arr = Json::makeArray();
        for (const auto& item : items)
            arr.push(citation::cslRecord(item.uid(), item.meta()));
        output = arr.dumpPretty();
    } else {
        for (const auto& item : items)
            output += citation::bibtex(item.uid(), item.meta());
    }
    Json out = Json::makeObject();
    out.set("format", format);
    out.set("count", static_cast<double>(items.size()));
    out.set("output", output);
    return out;
}

void AccessService::indexItemText(const std::string& vol, const Item& item) {
    if (item.isFolder() || item.deleted()) return;
    if (!textMime(item.mime())) {
        // Text provider (personas P2 12): non-text content may still
        // yield text (PDF, OCR of scans, ...) through an admin-configured
        // external command.
        if (!textProvider_ || !textProvider_->applies(item.mime())) {
            fts_->remove(vol, item.uid());
            return;
        }
        std::vector<uint8_t> data = storage_->readAll(vol, item.hash());
        if (data.empty()) {
            fts_->remove(vol, item.uid());
            return;
        }
        std::string text = textProvider_->text(
            data.data(), data.size(), item.mime());
        if (text.empty()) {
            fts_->remove(vol, item.uid());
            return;
        }
        fts_->index(vol, item.uid(), tokenize(text));
        return;
    }
    std::vector<uint8_t> data = storage_->readAll(vol, item.hash());
    std::string text(data.begin(), data.end());
    fts_->index(vol, item.uid(), tokenize(text));
}
} // namespace metafs
