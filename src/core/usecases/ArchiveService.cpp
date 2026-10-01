#include "core/usecases/ArchiveService.hpp"
#include <cstring>
#include <fstream>
#include <set>

namespace metafs {
namespace {

const char MAGIC[7] = "MARC1\n";
constexpr uint32_t MAGIC_LEN = 6;
// +z modifier (US-39): the zlib stream of a plain MARC1 archive
const char ZMAGIC[7] = "MARCZ\n";
constexpr uint32_t ZMAGIC_LEN = 6;

void putU32(std::vector<uint8_t>& buf, uint32_t v) {
    for (int i = 3; i >= 0; --i) buf.push_back(static_cast<uint8_t>(v >> (i * 8)));
}

uint32_t getU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
           static_cast<uint32_t>(p[2]) << 8 | static_cast<uint32_t>(p[3]);
}

void putU64(std::vector<uint8_t>& buf, uint64_t v) {
    for (int i = 7; i >= 0; --i) buf.push_back(static_cast<uint8_t>(v >> (i * 8)));
}

uint64_t getU64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v = (v << 8) | static_cast<uint64_t>(p[i]);
    return v;
}

std::vector<uint8_t> readFileBytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw Error(Errc::Io, "cannot open archive: " + path);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>());
}

void writeFileBytes(const std::string& path, const std::vector<uint8_t>& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) throw Error(Errc::Io, "cannot write archive: " + path);
    f.write(reinterpret_cast<const char*>(data.data()),
            static_cast<std::streamsize>(data.size()));
}

}  // namespace

ArchiveService::ArchiveService(std::shared_ptr<db::ItemRepository> items,
                               std::shared_ptr<storage::Storage> storage)
    : items_(std::move(items)), storage_(std::move(storage)) {}

void ArchiveService::setCompressor(
    std::shared_ptr<compress::Compressor> c) {
    compressor_ = std::move(c);
}

std::vector<uint8_t> ArchiveService::plainBytes(
    const std::vector<uint8_t>& data) const {
    if (data.size() < ZMAGIC_LEN ||
        std::memcmp(data.data(), ZMAGIC, ZMAGIC_LEN) != 0)
        return data;
    if (!compressor_)
        throw Error(Errc::Invalid,
                    "compressed archive, but no compression support is "
                    "available (built without zlib?)");
    return compressor_->inflate(data.data() + ZMAGIC_LEN,
                                data.size() - ZMAGIC_LEN);
}

std::vector<uint8_t> ArchiveService::plainBytesCompressed(
    const std::vector<uint8_t>& plain) const {
    if (!compressor_)
        throw Error(Errc::Invalid,
                    "compression requested, but no compression support is "
                    "available (built without zlib?)");
    std::vector<uint8_t> out(ZMAGIC, ZMAGIC + ZMAGIC_LEN);
    std::vector<uint8_t> payload =
        compressor_->deflate(plain.data(), plain.size());
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

void ArchiveService::collectTree(const std::string& vol, const std::string& uid,
                                 std::vector<Item>& out) {
    auto opt = items_->getItem(vol, uid);
    if (!opt) throw Error(Errc::NoEntry, "no such item: " + uid);
    out.push_back(*opt);
    if (opt->isFolder()) {
        for (const auto& child : items_->allItems(vol, false))
            if (child.parent() == uid) collectTree(vol, child.uid(), out);
    }
}

Json ArchiveService::writeArchive(
    const std::string& vol,
    const std::function<void(const uint8_t*, int64_t)>& sink,
    const std::vector<std::string>& uids, bool verbose, bool compressIt) {
    if (compressIt) {
        if (!compressor_)
            throw Error(Errc::Invalid,
                        "compression requested, but no compression support "
                        "is available (built without zlib?)");
        // buffer the plain stream, then emit the compressed wrapper
        std::vector<uint8_t> plain;
        Json report = writeArchive(
            vol,
            [&plain](const uint8_t* p, int64_t n) {
                plain.insert(plain.end(), p, p + n);
            },
            uids, verbose, false);
        std::vector<uint8_t> zipped(ZMAGIC, ZMAGIC + ZMAGIC_LEN);
        std::vector<uint8_t> payload = compressor_->deflate(
            plain.data(), plain.size());
        zipped.insert(zipped.end(), payload.begin(), payload.end());
        sink(zipped.data(), static_cast<int64_t>(zipped.size()));
        return report;
    }
    // Collect the full item set (uids + descendants)
    std::vector<Item> all;
    for (const auto& uid : uids) collectTree(vol, uid, all);
    // Dedup by uid (an item may be reachable twice)
    std::set<std::string> seen;
    std::vector<Item> items;
    for (const auto& it : all) {
        if (seen.count(it.uid())) continue;
        seen.insert(it.uid());
        items.push_back(it);
    }
    // Folders first so extraction can restore the tree bottom-up
    std::stable_sort(items.begin(), items.end(),
                     [](const Item& a, const Item& b) {
                         return a.isFolder() && !b.isFolder();
                     });

    std::vector<uint8_t> head(MAGIC, MAGIC + MAGIC_LEN);
    sink(head.data(), static_cast<int64_t>(head.size()));

    int64_t archived = 0;
    int64_t folders = 0;
    int64_t bytes = 0;
    std::vector<uint8_t> entry;
    for (const auto& item : items) {
        entry.clear();
        std::string meta = item.meta().dump();
        putU32(entry, static_cast<uint32_t>(meta.size() + 5));
        const char marker[6] = "ITEM\n";
        entry.insert(entry.end(), marker, marker + 5);
        entry.insert(entry.end(), meta.begin(), meta.end());
        std::vector<uint8_t> content;
        bool hasContent = false;
        if (!item.isFolder() && !item.hash().empty()) {
            content = storage_->readAll(vol, item.hash());
            hasContent = true;
        }
        if (hasContent) {
            putU64(entry, static_cast<uint64_t>(content.size()));
        } else {
            putU64(entry, 0);
        }
        sink(entry.data(), static_cast<int64_t>(entry.size()));
        if (hasContent) {
            sink(content.data(), static_cast<int64_t>(content.size()));
            bytes += static_cast<int64_t>(content.size());
        }
        if (item.isFolder())
            ++folders;
        else
            ++archived;
    }
    // Manifest: length-prefixed JSON at the end
    Json manifest = Json::makeObject();
    manifest.set("v", 1.0);
    manifest.set("volume", vol);
    manifest.set("entries",
                 static_cast<double>(archived + folders));
    std::string man = manifest.dump();
    std::vector<uint8_t> tail;
    putU32(tail, static_cast<uint32_t>(man.size()));
    tail.insert(tail.end(), man.begin(), man.end());
    sink(tail.data(), static_cast<int64_t>(tail.size()));

    Json report = Json::makeObject();
    report.set("archived", static_cast<double>(archived));
    report.set("folders", static_cast<double>(folders));
    report.set("bytes", static_cast<double>(bytes));
    if (verbose) report.set("verbose", true);
    return report;
}

Json ArchiveService::create(const std::string& vol, const std::string& path,
                            const std::vector<std::string>& uids,
                            bool verbose, bool compressIt) {
    std::vector<uint8_t> all;
    Json report =
        writeArchive(vol, [&all](const uint8_t* p, int64_t n) {
            all.insert(all.end(), p, p + n);
        }, uids, verbose, compressIt);
    writeFileBytes(path, all);
    return report;
}

Json ArchiveService::add(const std::string& vol, const std::string& path,
                        const std::vector<std::string>& uids, bool verbose,
                        bool compressIt) {
    // Load existing entries when the archive exists, then rewrite with
    // old + new (the format is a single stream, so append = rewrite).
    std::vector<Entry> oldEntries;
    Json oldManifest;
    std::vector<uint8_t> existing;
    bool had = false;
    {
        std::ifstream f(path, std::ios::binary);
        if (f) {
            existing = std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                                            std::istreambuf_iterator<char>());
            had = true;
        }
    }
    if (had) existing = plainBytes(existing);
    // Validate + keep the old entries (skip existing uids)
    std::set<std::string> newUids(uids.begin(), uids.end());
    std::set<std::string> existingUids;
    if (had && !parseArchive(existing, oldEntries, oldManifest)) {
        // not a valid archive: refuse rather than clobber
        throw Error(Errc::Invalid, "not a marc archive: " + path);
    }
    for (const auto& e : oldEntries)
        existingUids.insert(e.meta.get("uid").asString());

    std::vector<uint8_t> all(MAGIC, MAGIC + MAGIC_LEN);
    int64_t archived = 0;
    int64_t folders = 0;
    int64_t bytes = 0;
    auto emit = [&](const Entry& e) {
        std::string meta = e.meta.dump();
        putU32(all, static_cast<uint32_t>(meta.size() + 5));
        const char marker[6] = "ITEM\n";
        all.insert(all.end(), marker, marker + 5);
        all.insert(all.end(), meta.begin(), meta.end());
        if (e.hasContent) {
            putU64(all, static_cast<uint64_t>(e.content.size()));
            all.insert(all.end(), e.content.begin(), e.content.end());
            bytes += static_cast<int64_t>(e.content.size());
        }
    };
    for (const auto& e : oldEntries) emit(e);
    // New uids minus those already archived
    Json report;
    {
        std::vector<Item> collected;
        for (const auto& uid : uids) {
            if (existingUids.count(uid)) continue;
            collectTree(vol, uid, collected);
        }
        std::set<std::string> seen;
        std::vector<Item> items;
        for (const auto& it : collected) {
            if (seen.count(it.uid())) continue;
            seen.insert(it.uid());
            items.push_back(it);
        }
        std::stable_sort(items.begin(), items.end(),
                         [](const Item& a, const Item& b) {
                             return a.isFolder() && !b.isFolder();
                         });
        for (const auto& item : items) {
            Entry e;
            e.meta = item.meta();
            if (!item.isFolder() && !item.hash().empty()) {
                e.content = storage_->readAll(vol, item.hash());
                e.hasContent = true;
            }
            emit(e);
            if (item.isFolder())
                ++folders;
            else
                ++archived;
        }
    }
    // Manifest
    Json manifest = Json::makeObject();
    manifest.set("v", 1.0);
    manifest.set("volume", vol);
    manifest.set("entries", static_cast<double>(archived + folders));
    std::string man = manifest.dump();
    putU32(all, static_cast<uint32_t>(man.size()));
    all.insert(all.end(), man.begin(), man.end());
    if (compressIt) all = plainBytesCompressed(all);
    writeFileBytes(path, all);

    Json rep = Json::makeObject();
    rep.set("archived", static_cast<double>(archived));
    rep.set("folders", static_cast<double>(folders));
    rep.set("bytes", static_cast<double>(bytes));
    if (verbose) rep.set("verbose", true);
    return rep;
}

bool ArchiveService::parseArchive(const std::vector<uint8_t>& data,
                                  std::vector<Entry>& entries,
                                  Json& manifest) {
    entries.clear();
    if (data.size() < MAGIC_LEN + 4) return false;
    if (std::memcmp(data.data(), MAGIC, MAGIC_LEN) != 0) return false;
    size_t pos = MAGIC_LEN;
    // Entries first; the last 4-byte-prefixed JSON is the manifest.
    while (pos + 4 <= data.size()) {
        uint32_t metaLen = getU32(data.data() + pos);
        // The manifest appears when we've consumed everything: detect it
        // by checking if this is the final length-prefixed chunk. We
        // parse greedily: entries start with "ITEM\n".
        if (pos + 4 + metaLen > data.size()) return false;
        if (metaLen >= 7 && pos + 4 + 5 <= data.size() &&
            std::memcmp(data.data() + pos + 4, "ITEM\n", 5) == 0) {
            // entry
            std::string metaStr(
                reinterpret_cast<const char*>(data.data()) + pos + 4 + 5,
                metaLen - 5);
            Json meta;
            if (!Json::parse(metaStr, meta) || !meta.isObject())
                return false;
            pos += 4 + metaLen;
            if (pos + 8 > data.size()) return false;
            uint64_t contentLen = getU64(data.data() + pos);
            pos += 8;
            if (pos + contentLen > data.size()) return false;
            Entry e;
            e.meta = meta;
            if (contentLen > 0) {
                e.content.assign(data.begin() + static_cast<int64_t>(pos),
                                 data.begin() +
                                     static_cast<int64_t>(pos + contentLen));
                e.hasContent = true;
            }
            entries.push_back(std::move(e));
            pos += contentLen;
        } else {
            // manifest (the final chunk)
            std::string manStr(reinterpret_cast<const char*>(data.data()) + pos + 4,
                               metaLen);
            Json man;
            if (!Json::parse(manStr, man) || !man.isObject()) return false;
            manifest = man;
            pos += 4 + metaLen;
            return pos == data.size();
        }
    }
    return false;
}

Json ArchiveService::toc(const std::string& path) {
    auto data = plainBytes(readFileBytes(path));
    std::vector<Entry> entries;
    Json manifest;
    if (!parseArchive(data, entries, manifest))
        throw Error(Errc::Invalid, "not a marc archive: " + path);
    Json out = Json::makeArray();
    for (const auto& e : entries) {
        Json row = Json::makeObject();
        row.set("uid", e.meta.get("uid"));
        row.set("name", e.meta.get("name"));
        row.set("type", e.meta.get("type"));
        row.set("size", e.meta.get("size"));
        out.push(row);
    }
    return out;
}

Json ArchiveService::extract(const std::string& vol, const std::string& path,
                             const std::string& parentUid) {
    auto data = plainBytes(readFileBytes(path));
    std::vector<Entry> entries;
    Json manifest;
    if (!parseArchive(data, entries, manifest))
        throw Error(Errc::Invalid, "not a marc archive: " + path);
    Json errors = Json::makeArray();
    Json extractedUids = Json::makeArray();
    int64_t extracted = 0;
    int64_t folders = 0;
    // Folders are emitted first; parents are restored by uid when the
    // parent is part of the archive, else items land under parentUid.
    for (const auto& e : entries) {
        Json meta = e.meta;
        std::string uid = meta.get("uid").asString();
        std::string parent = meta.get("parent").asString();
        // remap parents: when the parent uid is not part of the archive
        // (including "0") and the caller gave an explicit non-root
        // parent, attach the item there instead
        bool parentInArchive = false;
        for (const auto& other : entries) {
            if (other.meta.get("uid").asString() == parent) {
                parentInArchive = true;
                break;
            }
        }
        if (!parentInArchive && !parentUid.empty() && parentUid != "0") {
            meta.set("parent", parentUid);
        }
        if (e.hasContent) {
            // Store content under its hash; verify hash integrity
            std::string storedHash =
                storage_->put(vol, e.content.data(),
                              static_cast<int64_t>(e.content.size()));
            std::string claimedHash = meta.get("hash").asString();
            if (!claimedHash.empty() && claimedHash != storedHash) {
                Json err = Json::makeObject();
                err.set("uid", uid);
                err.set("error", "hash mismatch: " + claimedHash +
                                     " != " + storedHash);
                errors.push(err);
                continue;
            }
        }
        Item item(meta);
        item.setUid(uid);
        items_->upsertItem(vol, item);
        extractedUids.push(uid);
        if (item.isFolder())
            ++folders;
        else
            ++extracted;
    }
    Json report = Json::makeObject();
    report.set("extracted", static_cast<double>(extracted));
    report.set("folders", static_cast<double>(folders));
    report.set("errors", errors);
    report.set("uids", extractedUids);
    return report;
}

}  // namespace metafs
