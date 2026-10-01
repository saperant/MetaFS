#pragma once

#include "accessapi/IAccessApi.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/AuthService.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace metafs {

// In-process Access API: wires the concrete adapters (SQLite, local storage,
// OpenSSL, SQL auth) into the use cases. Local mode: the SQL/storage access
// dictates the user (the effective OS user), per docs/plans/security.md §2.
class LocalAccessApi : public IAccessApi {
public:
    struct Options {
        std::string root;   // storage root, default /var/lib/metafs
        std::string dbPath; // SQLite database file, default <root>/metafs.db
        bool authEnabled = false;  // network-style auth (register/login)
    };

    explicit LocalAccessApi(Options opts);

    // ---- volumes ----
    Json volumesList() override;
    Json volumeCreate(const std::string& name) override;
    bool volumeDrop(const std::string& name) override;
    Json volumeInfo(const std::string& name) override;
    // ---- volume sharing grants ----
    Json volumeGrantAdd(const std::string& name, const std::string& username,
                        bool readWrite) override;
    bool volumeGrantRevoke(const std::string& name,
                           const std::string& username) override;
    Json volumeGrants(const std::string& name) override;
    Json volumeIndexAdd(const std::string& vol,
                        const std::string& key) override;
    Json volumeIndexDrop(const std::string& vol,
                         const std::string& key) override;
    Json volumeIndexList(const std::string& vol) override;
    Json searchSave(const std::string& vol, const std::string& name,
                    const Json& query, const std::string& sortKey,
                    bool descending) override;
    bool searchDelete(const std::string& vol,
                      const std::string& name) override;
    Json searchList(const std::string& vol) override;
    Json searchRun(const std::string& vol, const std::string& name,
                  int64_t skip, int64_t limit) override;

    // ---- items ----
    Json itemPut(const std::string& vol, const std::string& name,
                 const std::string& parentUid,
                 const std::string& srcPath) override;
    Json itemPutData(const std::string& vol, const std::string& name,
                     const std::string& parentUid, const char* data,
                     size_t len) override;
    bool itemGet(const std::string& vol, const std::string& uid,
                 const std::string& dstPath) override;
    bool itemGetContent(
        const std::string& vol, const std::string& uid,
        const std::function<void(const uint8_t*, int64_t)>& sink) override;
    Json itemMeta(const std::string& vol, const std::string& uid) override;
    Json itemMetaSet(const std::string& vol, const std::string& uid,
                     const Json& patch,
                     const std::vector<std::string>& removeKeys,
                     int64_t expectVersion) override;
    Json itemList(const std::string& vol,
                  const std::string& parentUid) override;
    Json itemFind(const std::string& vol, const Json& query,
                  const std::string& sortKey, bool descending, int64_t skip,
                  int64_t limit) override;
    Json itemFullTextSearch(const std::string& vol,
                            const std::string& term) override;
    bool itemRm(const std::string& vol, const std::string& uid) override;
    bool itemUndelete(const std::string& vol, const std::string& uid) override;
    bool itemPurge(const std::string& vol, const std::string& uid) override;
    Json itemTrash(const std::string& vol) override;
    Json itemCopy(const std::string& vol, const std::string& uid,
                  const std::string& newName,
                  const std::string& newParentUid) override;
    Json itemDuplicates(const std::string& vol) override;
    Json itemHistogram(const std::string& vol, const std::string& key,
                       double rangeStart, double rangeEnd,
                       int64_t buckets) override;
    Json itemAggregate(const std::string& vol,
                       const Json& pipeline) override;
    Json itemAnalyze(const std::string& vol,
                     const std::string& uid) override;
    Json itemCite(const std::string& vol, const std::string& uid,
                  const std::string& identifier) override;
    Json itemExportCitation(const std::string& vol,
                            const std::vector<std::string>& uids,
                            const std::string& format) override;
    Json itemRename(const std::string& vol, const std::string& uid,
                    const std::string& newName) override;
    Json itemMove(const std::string& vol, const std::string& uid,
                  const std::string& newParentUid) override;
    Json itemVersions(const std::string& vol,
                      const std::string& uid) override;
    Json itemRelate(const std::string& vol, const std::string& uid,
                    const std::vector<std::string>& targets) override;
    Json itemUnrelate(const std::string& vol, const std::string& uid,
                      const std::vector<std::string>& targets) override;
    Json itemRelated(const std::string& vol,
                     const std::string& uid) override;
    Json itemCollect(const std::string& vol, const std::string& uid,
                     const std::vector<std::string>& targets) override;
    Json itemUncollect(const std::string& vol, const std::string& uid,
                       const std::vector<std::string>& targets) override;
    Json itemCollection(const std::string& vol,
                        const std::string& uid) override;
    Json itemMkdir(const std::string& vol, const std::string& name,
                   const std::string& parentUid) override;

    // ---- maintenance ----
    Json fsck(const std::string& vol,
              const std::vector<std::string>& passes) override;
    Json fsinfo(const std::string& vol) override;

    // ---- metadata extraction ----
    Json itemExtract(const std::string& vol, bool all,
                     const std::vector<std::string>& uids) override;
    // ---- thumbnails ----
    bool itemThumb(const std::string& vol, const std::string& uid,
                   const std::function<void(const uint8_t*, int64_t)>& sink) override;
    Json archiveCreate(const std::string& vol, const std::string& path,
                       const std::vector<std::string>& uids, bool verbose,
                       bool compressed) override;
    Json archiveAdd(const std::string& vol, const std::string& path,
                    const std::vector<std::string>& uids, bool verbose,
                    bool compressed) override;
    Json archiveToc(const std::string& path) override;
    Json archiveExtract(const std::string& vol, const std::string& path,
                        const std::string& parentUid) override;
    Json itemTrigger(const std::string& vol, const std::string& handler,
                     const std::string& event, const std::string& uid) override;
    Json triggersReport() override;
    Json itemThumbs(const std::string& vol, bool all,
                    const std::vector<std::string>& uids) override;

    // ---- per-user quota / space accounting ----
    Json userQuota(const std::string& username) override;
    Json userQuotaSet(const std::string& username, int64_t quota) override;

    // ---- auth ----
    Json authRegister(const std::string& username, const std::string& secret,
                     bool admin) override;
    Json authLogin(const std::string& username,
                   const std::string& secret) override;
    bool authLogout(const std::string& token) override;
    Json authVerify(const std::string& token) override;

    const std::string& storageRoot() const { return storageRoot_; }

private:
    AuthContext ambientContext() const;

    std::shared_ptr<db::ItemRepository> items_;
    std::shared_ptr<db::FtsRepository> fts_;
    std::shared_ptr<db::UserRepository> users_;
    std::shared_ptr<storage::Storage> storage_;
    std::shared_ptr<crypto::CryptoProvider> crypto_;
    std::unique_ptr<AccessService> access_;
    std::unique_ptr<AuthService> auth_;
    bool authEnabled_;
    std::string storageRoot_;
    int64_t ambientUserId_ = 0;
    std::string ambientUsername_;
};

} // namespace metafs
