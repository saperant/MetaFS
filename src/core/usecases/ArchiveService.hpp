#pragma once
#include "core/entities/Errors.hpp"
#include "core/entities/Item.hpp"
#include "core/entities/Json.hpp"
#include "core/ports/db/ItemRepository.hpp"
#include "core/ports/storage/Storage.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace metafs {

// marc archive format (spec quickreference: `marc c/a/t/x`, modifiers
// +v verbose, +z compression, archive name '-' = stdin/stdout).
//
// Off-volume backup story: an archive carries items *with all their
// metadata* plus content, and serves as the migration path between
// databases/storage backends. The format is self-describing and
// forward-compatible:
//
//   magic     "MARC1\n"                     (6 bytes)
//   [entry]*
//   manifest  length-prefixed JSON array: {"v": 1, "entries": n,
//             "volume": str, "created": epoch}
//
// entry:
//   "ITEM\n"                                   (5 bytes)
//   u32 metaLen, meta JSON (item metadata incl. uid/name/hash/...)
//   u64 contentLen, content bytes (absent for folders)
//
// Extraction recreates folders and items via the repositories; item
// metadata is restored verbatim (hashes are re-verified against stored
// content, mismatches are reported and skipped).
class ArchiveService {
public:
    ArchiveService(std::shared_ptr<db::ItemRepository> items,
                   std::shared_ptr<storage::Storage> storage);

    // marc c <archive> <uid>... : write the given items (folders
    // recursively include all descendants) to the archive. Returns a
    // report {"archived": n, "folders": m, "bytes": b}.
    Json create(const std::string& vol, const std::string& path,
                const std::vector<std::string>& uids, bool verbose);

    // marc a <archive> <uid>... : append items to an existing archive
    // (or create it). Same report as create().
    Json add(const std::string& vol, const std::string& path,
             const std::vector<std::string>& uids, bool verbose);

    // marc t <archive> : table of contents. Returns a JSON array of the
    // archived item metadata (name, type, size, uid).
    Json toc(const std::string& path);

    // marc x <archive> : extract all items into the volume. Folders
    // first, then files; parent links are remapped to the archived uids
    // when they exist, else to the volume root. Returns a report
    // {"extracted": n, "folders": m, "errors": [...]}.
    Json extract(const std::string& vol, const std::string& path,
                 const std::string& parentUid);

    // ---- low-level (used by CLI '-' stdin/stdout streaming) ----
    // Write an archive to a stream sink from the given uids.
    Json writeArchive(const std::string& vol,
                      const std::function<void(const uint8_t*, int64_t)>& sink,
                      const std::vector<std::string>& uids, bool verbose);
    // Read an archive from a byte buffer (full in-memory read; archives
    // are bounded by volume size).
    struct Entry {
        Json meta;
        std::vector<uint8_t> content;
        bool hasContent = false;
    };
    static bool parseArchive(const std::vector<uint8_t>& data,
                             std::vector<Entry>& entries, Json& manifest);

private:
    void collectTree(const std::string& vol, const std::string& uid,
                     std::vector<Item>& out);
    std::shared_ptr<db::ItemRepository> items_;
    std::shared_ptr<storage::Storage> storage_;
};

}  // namespace metafs
