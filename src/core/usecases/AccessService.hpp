#pragma once

#include "core/entities/Errors.hpp"
#include "core/entities/Item.hpp"
#include "core/entities/Json.hpp"
#include "core/ports/extract/CitationProvider.hpp"
#include "core/ports/extract/SemanticsProvider.hpp"
#include "core/ports/extract/TextProvider.hpp"
#include "core/entities/Query.hpp"
#include "core/ports/crypto/CryptoProvider.hpp"
#include "core/ports/geo/GeoLookup.hpp"
#include "core/ports/db/FtsRepository.hpp"
#include "core/ports/db/ItemRepository.hpp"
#include "core/ports/db/UserRepository.hpp"
#include "core/ports/storage/Storage.hpp"
#include "core/usecases/ExtractionService.hpp"
#include "core/usecases/TriggerService.hpp"
#include "core/usecases/ArchiveService.hpp"
#include "core/usecases/ThumbService.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace metafs {

// Context of the user performing an operation (multi-user support):
// - local mode: ambient context from the effective OS user
// - network mode: resolved from the session token by the server
struct AuthContext {
    int64_t userId = 0;
    std::string username;
    bool isAdmin = false;
};

// The Access API use case (see docs/plans/architecture.md): all consumers
// (C++ library, CLI, FUSE, network, web) operate on volumes/items through
// this service. Enforces authorization (security plan §2).
class AccessService {
public:
    AccessService(std::shared_ptr<db::ItemRepository> items,
                  std::shared_ptr<db::FtsRepository> fts,
                  std::shared_ptr<storage::Storage> storage,
                  std::shared_ptr<crypto::CryptoProvider> crypto = nullptr);

    // ---- volumes ----
    Json volumesList();
    Json volumeCreate(const AuthContext& ctx, const std::string& name);
    bool volumeDrop(const AuthContext& ctx, const std::string& name);
    Json volumeInfo(const AuthContext& ctx, const std::string& name);
    void requireVolume(const std::string& name);
    // ---- volume sharing grants (security plan §8, personas P2) ----
    // Grant a user read (readWrite=false) or read-write access to a
    // volume. Only the volume owner or an admin can grant.
    Json volumeGrantAdd(const AuthContext& ctx, const std::string& name,
                        const std::string& username, bool readWrite);
    bool volumeGrantRevoke(const AuthContext& ctx, const std::string& name,
                           const std::string& username);
    // All grants of a volume: [{ "user", "read_write" }]. Owner or admin.
    Json volumeGrants(const AuthContext& ctx, const std::string& name);
    // ---- per-key metadata indexes (personas P2 13) ----
    // Create/drop/list a per-key metadata index on a volume (owner or
    // admin only). createIndex returns {"key", "index"}.
    Json volumeIndexAdd(const AuthContext& ctx, const std::string& vol,
                        const std::string& key);
    Json volumeIndexDrop(const AuthContext& ctx, const std::string& vol,
                         const std::string& key);
    Json volumeIndexList(const AuthContext& ctx, const std::string& vol);

    // ---- saved searches / smart folders (personas P2 14) ----
    // Upsert a named query on a volume for the calling user. Replacing
    // another user's name is denied. query must be a JSON object.
    Json searchSave(const AuthContext& ctx, const std::string& vol,
                   const std::string& name, const Json& query,
                   const std::string& sortKey, bool descending);
    bool searchDelete(const AuthContext& ctx, const std::string& vol,
                      const std::string& name);
    // All saved searches of a volume (any owner): name -> query.
    Json searchList(const AuthContext& ctx, const std::string& vol);
    // Execute a saved search by name under the caller's permissions.
    Json searchRun(const AuthContext& ctx, const std::string& vol,
                  const std::string& name, int64_t skip, int64_t limit);

    // ---- items ----
    Json itemPut(const AuthContext& ctx, const std::string& vol,
                 const std::string& parentUid, const std::string& name,
                 const uint8_t* data, int64_t size, const std::string& mime);
    Json itemPutFolder(const AuthContext& ctx, const std::string& vol,
                       const std::string& parentUid, const std::string& name);
    bool itemGet(const AuthContext& ctx, const std::string& vol,
                 const std::string& uid, const std::string& dstPath);
    // Stream item content to a sink (no temp file); also bumps atime.
    // Returns false only on storage failure; throws on missing/forbidden.
    bool itemGetContent(const AuthContext& ctx, const std::string& vol,
                        const std::string& uid,
                        const std::function<void(const uint8_t*, int64_t)>& sink);
    Json itemMeta(const AuthContext& ctx, const std::string& vol,
                  const std::string& uid);
    // Optimistic concurrency (milestone 7): when expectVersion > 0 it
    // must match the item's current "version" or the write throws
    // Errc::Conflict. Every successful meta write bumps "version" by 1
    // (version stays system-controlled, like uid). expectVersion <= 0
    // skips the check (legacy behavior).
    Json itemMetaSet(const AuthContext& ctx, const std::string& vol,
                     const std::string& uid, const Json& patch,
                     const std::vector<std::string>& removeKeys,
                     int64_t expectVersion = 0);
    Json itemList(const AuthContext& ctx, const std::string& vol,
                  const std::string& parentUid);
    // ---- related items (milestone 7; Zotero "Related" study) ----
    // Symmetric, non-transitive links between items of one volume,
    // stored in the "related" key (array of uids) on both items.
    // Relating A to B also relates B to A; an existing link is a no-op.
    // Write access is required on both items. Returns A's metadata.
    Json itemRelate(const AuthContext& ctx, const std::string& vol,
                    const std::string& uid,
                    const std::vector<std::string>& targets);
    // Remove links previously created by itemRelate (also symmetric).
    // Throws Errc::NoEntry when the items are not related. Returns
    // A's metadata.
    Json itemUnrelate(const AuthContext& ctx, const std::string& vol,
                      const std::string& uid,
                      const std::vector<std::string>& targets);
    // Metadata of all items related to the given one (read access).
    // Items that no longer exist (purged) are skipped.
    Json itemRelated(const AuthContext& ctx, const std::string& vol,
                     const std::string& uid);
    // ---- ordered collections (US-36; playlists) ----
    // An item with a "list" key (ordered array of uids) is a collection.
    // itemCollect appends the targets in call order; a target already
    // in the collection keeps its position (no-op). The targets must
    // exist. Returns the collection item's metadata.
    Json itemCollect(const AuthContext& ctx, const std::string& vol,
                     const std::string& uid,
                     const std::vector<std::string>& targets);
    // Remove members from a collection (Errc::NoEntry when a target is
    // not a member). Returns the collection item's metadata.
    Json itemUncollect(const AuthContext& ctx, const std::string& vol,
                       const std::string& uid,
                       const std::vector<std::string>& targets);
    // The member items in collection order. Members that are trashed
    // or purged are skipped (an undeleted member reappears in place).
    Json itemCollection(const AuthContext& ctx, const std::string& vol,
                        const std::string& uid);
    Json itemFind(const AuthContext& ctx, const std::string& vol,
                 const Json& query, const std::string& sortKey, bool descending,
                 int64_t skip, int64_t limit);
    Json itemFullTextSearch(const AuthContext& ctx, const std::string& vol,
                            const std::string& term);
    bool itemRm(const AuthContext& ctx, const std::string& vol,
                const std::string& uid);
    bool itemUndelete(const AuthContext& ctx, const std::string& vol,
                      const std::string& uid);
    bool itemPurge(const AuthContext& ctx, const std::string& vol,
                   const std::string& uid);
    Json itemTrash(const AuthContext& ctx, const std::string& vol);
    Json itemCopy(const AuthContext& ctx, const std::string& vol,
                  const std::string& uid, const std::string& newName,
                  const std::string& newParentUid);
    Json itemDuplicates(const AuthContext& ctx, const std::string& vol);
    Json itemHistogram(const AuthContext& ctx, const std::string& vol,
                       const std::string& key, double rangeStart, double rangeEnd,
                       int64_t buckets);
    // Aggregation pipeline (spec programming.md section 5, personas P2 9):
    // stages $match/$project/$unwind/$group/$sort/$limit/$skip/$sample with
    // accumulators $sum/$avg/$min/$max/$push/$addToSet and $-expressions
    // ($field refs, $add/$subtract/$multiply/$divide/$toLower/$toUpper/
    // $concat/$literal). Returns the resulting documents as a JSON array.
    Json itemAggregate(const AuthContext& ctx, const std::string& vol,
                       const Json& pipeline);

    Json itemRename(const AuthContext& ctx, const std::string& vol,
                    const std::string& uid, const std::string& newName);
    Json itemMove(const AuthContext& ctx, const std::string& vol,
                  const std::string& uid, const std::string& newParentUid);
    // Version chains: all revisions of a name (see docs/personas.md P1 #8).
    // Walks "next"/"prior" links from any revision; returns per-revision
    // metadata, newest first. Prior revisions stay content-addressable
    // (get by uid) until purged.
    Json itemVersions(const AuthContext& ctx, const std::string& vol,
                      const std::string& uid);

    // ---- per-user quota / space accounting (personas P2) ----
    // Attach a UserRepository to enforce per-user storage quotas.
    // Without one, writes are unlimited (single-user / local setups).
    void setUserRepository(std::shared_ptr<db::UserRepository> users);
    // Attach a text provider (personas P2 12) so non-text items whose
    // content yields text (PDFs, scans under OCR, ...) are full-text
    // indexed too. Without one, only plain-text MIMEs are indexed.
    void setTextProvider(std::shared_ptr<extract::TextProvider> tp);
    // Attach a semantics provider (personas P2 15) so items can be
    // analyzed by an external faces/objects/sentiment service. Without
    // one, itemAnalyze reports Errc::Invalid.
    void setSemanticsProvider(std::shared_ptr<extract::SemanticsProvider> sp);
    // Built-in fallback semantics provider (spec semantics.md §2.1 text
    // feeds), used by itemAnalyze when no external provider applies.
    void setBuiltinSemanticsProvider(
        std::shared_ptr<extract::SemanticsProvider> sp);
    // Run the semantics provider over an item's content and merge the
    // result under semantics.* (spec semantics.md). Requires write
    // access to the item; returns the updated metadata.
    Json itemAnalyze(const AuthContext& ctx, const std::string& vol,
                     const std::string& uid);
    // Attach a citation provider (personas P3) so bibliographic
    // identifiers (DOI, arXiv, ISBN) can be resolved. Without one,
    // itemCite reports Errc::Invalid.
    void setCitationProvider(std::shared_ptr<extract::CitationProvider> cp);
    // Resolve an identifier via the citation provider and merge the
    // record under citation.*. Requires write access; returns the
    // updated metadata.
    Json itemCite(const AuthContext& ctx, const std::string& vol,
                  const std::string& uid, const std::string& identifier);
    // Citation interchange export (milestone 7): translate the
    // citation.* metadata (with top-level fallbacks) of the given items
    // to "csl" (CSL JSON) or "bibtex". Read access; returns
    // {"format", "count", "output"} where output is the CSL JSON array
    // or the concatenated BibTeX entries.
    Json itemExportCitation(const AuthContext& ctx, const std::string& vol,
                            const std::vector<std::string>& uids,
                            const std::string& format);
    // Usage report for a user: { "user", "quota" (-1 = unlimited),
    // "usage", "available", "items" } summed over all volumes. Any user
    // may query their own usage; admins may query anyone.
    Json userQuota(const AuthContext& ctx, const std::string& username);
    // Set a user's quota in bytes (negative = unlimited). Admin only.
    Json userQuotaSet(const AuthContext& ctx, const std::string& username,
                      int64_t quota);

    // ---- maintenance ----
    Json fsck(const AuthContext& ctx, const std::string& vol,
              const std::vector<std::string>& passes);
    Json fsinfo(const AuthContext& ctx, const std::string& vol);
    Json statfs(const AuthContext& ctx, const std::string& vol);

    // ---- metadata extraction (spec handbook 9, handlers) ----
    // Attach an ExtractionService to trigger extraction on every write.
    // Without one, writes store metadata unchanged (extraction optional).
    void setExtractionService(std::shared_ptr<ExtractionService> extraction);
    // Manual re-extraction of specific items (by uid) or the whole volume
    // (all=true). Returns a report {"extracted", "keys_updated", "errors"}.
    Json itemExtract(const AuthContext& ctx, const std::string& vol, bool all,
                     const std::vector<std::string>& uids);

    // ---- marc archives (spec quickreference: marc c/a/t/x) ----
    // Attach an ArchiveService for off-volume backup/restore. Without
    // one, archive operations throw (the service needs the storage port).
    void setArchiveService(std::shared_ptr<ArchiveService> archive);
    // marc c <path> <uid>... : archive items (folders recursively).
    Json archiveCreate(const AuthContext& ctx, const std::string& vol,
                      const std::string& path,
                      const std::vector<std::string>& uids, bool verbose,
                      bool compressed = false);
    // marc a <path> <uid>... : append items to an archive.
    Json archiveAdd(const AuthContext& ctx, const std::string& vol,
                    const std::string& path,
                    const std::vector<std::string>& uids, bool verbose,
                    bool compressed = false);
    // marc t <path> : table of contents.
    Json archiveToc(const AuthContext& ctx, const std::string& path);
    // marc x <path> : extract into the volume under parentUid.
    Json archiveExtract(const AuthContext& ctx, const std::string& vol,
                        const std::string& path,
                        const std::string& parentUid);

    // ---- triggers (spec programming guide 1.1) ----
    // Attach a TriggerService to fire item/volume events (update, create,
    // mkdir, meta, delete, undelete, purge, open) at registered plugins.
    // Without one, no events fire (the trigger system is optional).
    void setTriggerService(std::shared_ptr<TriggerService> triggers);
    // Manual fire (spec handbook: mtrigger [handler] [trigger] [uid]):
    // dispatch one event to a named trigger (or all) on an item or the
    // volume. Returns a report { "fired": n, "errors": [...] }.
    Json itemTrigger(const AuthContext& ctx, const std::string& vol,
                     const std::string& handler, const std::string& event,
                     const std::string& uid);
    // Registered triggers listing (mtrigger / fsinfo "triggers").
    Json triggersReport() const;

    // ---- location (spec quickreference "Location/GPS") ----
    // Attach a GeoLookup to resolve `location.city` (and optionally
    // `location.country`) to `location.lat`/`location.long` coordinates
    // when metadata is set, and to answer `location:` find terms.
    // Without one, cities are stored as-is (geo queries need coordinates).
    void setGeoLookup(std::shared_ptr<geo::GeoLookup> geo);
    // Resolve a city/country to a place; false when no lookup is attached
    // or the city is unknown. Exposed to frontends (CLI/RPC/web).
    bool geoResolve(const std::string& city, const std::string& country,
                    geo::Place& out);

    // ---- thumbnails (spec handbook 9, `thumb.*` keys) ----
    // Attach a ThumbService to generate thumbnails on every image write.
    // Without one, writes store metadata unchanged (thumbnails optional).
    void setThumbService(std::shared_ptr<ThumbService> thumbs);

    // Stream the item's thumbnail PNG to a sink, generating it lazily when
    // the item has none yet (or its object is missing). Returns false when
    // the item is not a decodable image; throws on missing/forbidden items.
    bool itemThumb(const AuthContext& ctx, const std::string& vol,
                   const std::string& uid,
                   const std::function<void(const uint8_t*, int64_t)>& sink);

    // Manual (re-)generation of thumbnails for specific items (by uid) or
    // the whole volume (all=true; non-image items are skipped). Returns a
    // report {"thumbnailed", "skipped", "errors"}.
    Json itemThumbs(const AuthContext& ctx, const std::string& vol, bool all,
                    const std::vector<std::string>& uids);

    // ---- helpers exposed to adapters ----
    static bool validVolumeName(const std::string& name);
    static bool validUid(const std::string& uid);
    static std::string guessMime(const std::string& name);
    static std::vector<std::string> tokenize(const std::string& text);

private:
    std::shared_ptr<extract::TextProvider> textProvider_;
    std::shared_ptr<extract::SemanticsProvider> semanticsProvider_;
    std::shared_ptr<extract::SemanticsProvider> builtinSemanticsProvider_;
    std::shared_ptr<extract::CitationProvider> citationProvider_;
    Item loadItem(const std::string& vol, const std::string& uid);
    void checkRead(const AuthContext& ctx, const std::string& vol,
                   const Item& item);
    void checkWrite(const AuthContext& ctx, const std::string& vol,
                    const Item& item);
    bool hasGrant(const AuthContext& ctx, const std::string& vol,
                  int wantBits);
    void indexItemText(const std::string& vol, const Item& item);
    bool matchesMode(const AuthContext& ctx, const Item& item, int64_t wantBits);
    int64_t userUsage(const std::string& username, int64_t* itemCount);
    void checkQuota(const std::string& username, int64_t addBytes);

    std::shared_ptr<db::ItemRepository> items_;
    std::shared_ptr<db::FtsRepository> fts_;
    std::shared_ptr<storage::Storage> storage_;
    std::shared_ptr<crypto::CryptoProvider> crypto_;
    std::shared_ptr<ExtractionService> extraction_;
    std::shared_ptr<ThumbService> thumbs_;
    std::shared_ptr<geo::GeoLookup> geo_;
    std::shared_ptr<TriggerService> triggers_;
    std::shared_ptr<ArchiveService> archive_;
    std::shared_ptr<db::UserRepository> users_;
    void fireTrigger(const std::string& event, const std::string& vol,
                     const Item& item,
                     const std::vector<std::string>& keys = {});
    Json expandLocationQuery(const Json& query) const;
};

} // namespace metafs
