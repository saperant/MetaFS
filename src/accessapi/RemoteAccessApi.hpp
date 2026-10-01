#pragma once

#include "accessapi/IAccessApi.hpp"

#include <cstdint>
#include <mutex>
#include <string>

namespace metafs {

// Network Access API client: same IAccessApi surface, serialized as JSON
// over a length-prefixed TCP protocol (see docs/plans/milestones.md M4).
// Each call is a single request/response pair on a persistent connection.
class RemoteAccessApi : public IAccessApi {
public:
    RemoteAccessApi(std::string host, uint16_t port);
    ~RemoteAccessApi() override;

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

    void setToken(const std::string& token) { token_ = token; }

private:
    Json call(const std::string& method, const Json& args);
    Json callChecked(const std::string& method, const Json& args);
    void ensureConnected();
    bool boolCall(const std::string& method, const Json& args);

    std::string host_;
    uint16_t port_;
    int fd_ = -1;
    std::string token_;
    std::mutex mu_;
};

} // namespace metafs
