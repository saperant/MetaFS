#pragma once

#include "core/entities/Json.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace metafs {

// The Access API (see docs/plans/architecture.md): the single contract used
// by the C++ library, the CLI, FUSE, the network client/server and the web
// server. LocalAccessApi implements it in-process; RemoteAccessApi
// implements it over the network protocol.
class IAccessApi {
public:
    virtual ~IAccessApi() = default;

    // ---- volumes ----
    virtual Json volumesList() = 0;
    virtual Json volumeCreate(const std::string& name) = 0;
    virtual bool volumeDrop(const std::string& name) = 0;
    virtual Json volumeInfo(const std::string& name) = 0;
    // ---- volume sharing grants (security plan §8) ----
    virtual Json volumeGrantAdd(const std::string& name,
                                const std::string& username,
                                bool readWrite) = 0;
    virtual bool volumeGrantRevoke(const std::string& name,
                                   const std::string& username) = 0;
    virtual Json volumeGrants(const std::string& name) = 0;
    // ---- per-key metadata indexes (personas P2 13) ----
    virtual Json volumeIndexAdd(const std::string& vol,
                                const std::string& key) = 0;
    virtual Json volumeIndexDrop(const std::string& vol,
                                 const std::string& key) = 0;
    virtual Json volumeIndexList(const std::string& vol) = 0;
    // ---- saved searches / smart folders (personas P2 14) ----
    virtual Json searchSave(const std::string& vol, const std::string& name,
                            const Json& query, const std::string& sortKey,
                            bool descending) = 0;
    virtual bool searchDelete(const std::string& vol,
                              const std::string& name) = 0;
    virtual Json searchList(const std::string& vol) = 0;
    virtual Json searchRun(const std::string& vol, const std::string& name,
                          int64_t skip, int64_t limit) = 0;

    // ---- items ----
    virtual Json itemPut(const std::string& vol, const std::string& name,
                         const std::string& parentUid,
                         const std::string& srcPath) = 0;
    virtual Json itemPutData(const std::string& vol, const std::string& name,
                             const std::string& parentUid, const char* data,
                             size_t len) = 0;
    virtual bool itemGet(const std::string& vol, const std::string& uid,
                         const std::string& dstPath) = 0;
    // Stream item content to a sink (binary-safe, no temp file).
    virtual bool itemGetContent(
        const std::string& vol, const std::string& uid,
        const std::function<void(const uint8_t*, int64_t)>& sink) = 0;
    virtual Json itemMeta(const std::string& vol, const std::string& uid) = 0;
    virtual Json itemMetaSet(const std::string& vol, const std::string& uid,
                             const Json& patch,
                             const std::vector<std::string>& removeKeys,
                             int64_t expectVersion) = 0;
    virtual Json itemList(const std::string& vol,
                          const std::string& parentUid) = 0;
    virtual Json itemFind(const std::string& vol, const Json& query,
                          const std::string& sortKey, bool descending,
                          int64_t skip, int64_t limit) = 0;
    virtual Json itemFullTextSearch(const std::string& vol,
                                    const std::string& term) = 0;
    virtual bool itemRm(const std::string& vol, const std::string& uid) = 0;
    virtual bool itemUndelete(const std::string& vol,
                              const std::string& uid) = 0;
    virtual bool itemPurge(const std::string& vol, const std::string& uid) = 0;
    virtual Json itemTrash(const std::string& vol) = 0;
    virtual Json itemCopy(const std::string& vol, const std::string& uid,
                          const std::string& newName,
                          const std::string& newParentUid) = 0;
    virtual Json itemDuplicates(const std::string& vol) = 0;
    virtual Json itemHistogram(const std::string& vol, const std::string& key,
                               double rangeStart, double rangeEnd,
                               int64_t buckets) = 0;
    // Aggregation pipeline (spec programming.md section 5): stages
    // $match/$project/$unwind/$group/$sort/$limit/$skip/$sample.
    virtual Json itemAggregate(const std::string& vol,
                               const Json& pipeline) = 0;
    // Semantics analysis (personas P2 15, spec semantics.md): run the
    // configured provider over the item and merge semantics.* metadata.
    virtual Json itemAnalyze(const std::string& vol,
                             const std::string& uid) = 0;
    // Citation resolution (personas P3): resolve a DOI/arXiv/ISBN via
    // the configured provider and merge citation.* metadata.
    virtual Json itemCite(const std::string& vol, const std::string& uid,
                          const std::string& identifier) = 0;
    // Citation interchange export (milestone 7): "csl" or "bibtex" from
    // the citation.* metadata of the given items. Returns
    // {"format", "count", "output"}.
    virtual Json itemExportCitation(
        const std::string& vol, const std::vector<std::string>& uids,
        const std::string& format) = 0;
    virtual Json itemRename(const std::string& vol, const std::string& uid,
                            const std::string& newName) = 0;
    virtual Json itemMove(const std::string& vol, const std::string& uid,
                          const std::string& newParentUid) = 0;
    // Version chains: revisions of a name, newest first (see personas P1 #8).
    virtual Json itemVersions(const std::string& vol,
                              const std::string& uid) = 0;
    // ---- related items (milestone 7) ----
    // Symmetric links stored in the "related" key on both items; see
    // AccessService. relate/unrelate return the item's metadata,
    // related returns an array of the linked items' metadata.
    virtual Json itemRelate(const std::string& vol, const std::string& uid,
                           const std::vector<std::string>& targets) = 0;
    virtual Json itemUnrelate(const std::string& vol, const std::string& uid,
                              const std::vector<std::string>& targets) = 0;
    virtual Json itemRelated(const std::string& vol,
                             const std::string& uid) = 0;
    // ---- ordered collections (US-36; playlists) ----
    // An item with a "list" key (ordered array of uids) is a
    // collection. Collect appends targets in order (an existing
    // member keeps its position); uncollect removes. Both return the
    // collection item's metadata; itemCollection returns the member
    // items in order (trashed/purged members skipped).
    virtual Json itemCollect(const std::string& vol, const std::string& uid,
                             const std::vector<std::string>& targets) = 0;
    virtual Json itemUncollect(const std::string& vol, const std::string& uid,
                               const std::vector<std::string>& targets) = 0;
    virtual Json itemCollection(const std::string& vol,
                               const std::string& uid) = 0;
    virtual Json itemMkdir(const std::string& vol, const std::string& name,
                           const std::string& parentUid) = 0;

    // ---- maintenance ----
    virtual Json fsck(const std::string& vol,
                      const std::vector<std::string>& passes) = 0;
    virtual Json fsinfo(const std::string& vol) = 0;

    // ---- metadata extraction ----
    // Manual re-extraction of specific items (by uid) or the whole volume
    // (all=true). Returns a report {"extracted", "keys_updated", "errors"}.
    virtual Json itemExtract(const std::string& vol, bool all,
                             const std::vector<std::string>& uids) = 0;

    // ---- marc archives ----
    // marc c/a/t/x (spec quickreference): off-volume backup with all
    // metadata; also the migration path between databases.
    virtual Json archiveCreate(const std::string& vol, const std::string& path,
                              const std::vector<std::string>& uids,
                              bool verbose, bool compressed = false) = 0;
    virtual Json archiveAdd(const std::string& vol, const std::string& path,
                            const std::vector<std::string>& uids,
                            bool verbose, bool compressed = false) = 0;
    virtual Json archiveToc(const std::string& path) = 0;
    virtual Json archiveExtract(const std::string& vol,
                                const std::string& path,
                                const std::string& parentUid) = 0;
    // ---- triggers ----
    // Manual fire (spec handbook: mtrigger [handler] [trigger] [uid]).
    // Returns a report { "fired": n, "errors": [...] }.
    virtual Json itemTrigger(const std::string& vol, const std::string& handler,
                             const std::string& event,
                             const std::string& uid) = 0;
    // Registered triggers listing (mtrigger / fsinfo "triggers").
    virtual Json triggersReport() = 0;
    // ---- thumbnails ----
    // Stream the item's thumbnail PNG to a sink, generating it lazily when
    // the item has none yet. Returns false for non-image items.
    virtual bool itemThumb(const std::string& vol, const std::string& uid,
                            const std::function<void(const uint8_t*, int64_t)>& sink) = 0;
    // Manual (re-)generation for specific items or the whole volume.
    // Returns a report {"thumbnailed", "skipped", "errors"}.
    virtual Json itemThumbs(const std::string& vol, bool all,
                            const std::vector<std::string>& uids) = 0;

    // ---- per-user quota / space accounting (personas P2) ----
    // Usage report {"user", "quota", "usage", "available", "items"}.
    virtual Json userQuota(const std::string& username) = 0;
    // Set a user's quota in bytes (negative = unlimited). Admin only.
    virtual Json userQuotaSet(const std::string& username, int64_t quota) = 0;

    // ---- auth (network mode; local mode uses ambient context) ----
    virtual Json authRegister(const std::string& username,
                              const std::string& secret, bool admin) = 0;
    virtual Json authLogin(const std::string& username,
                           const std::string& secret) = 0;
    virtual bool authLogout(const std::string& token) = 0;
    virtual Json authVerify(const std::string& token) = 0;
};

using AccessApiPtr = std::shared_ptr<IAccessApi>;

} // namespace metafs
