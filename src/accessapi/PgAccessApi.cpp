#include "accessapi/PgAccessApi.hpp"

#include "adapters/extractors/BuiltInExtractors.hpp"
#include "adapters/geo/GeonamesLookup.hpp"
#include "adapters/triggers/CommandTriggers.hpp"
#include "core/usecases/ArchiveService.hpp"
#include "core/usecases/TriggerService.hpp"
#include "adapters/thumbs/BuiltInThumbs.hpp"
#include "core/usecases/ThumbService.hpp"

#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "adapters/sqlauth/SqlAuthenticator.hpp"
#include "adapters/pgdb/PostgresDatabase.hpp"

#include <cstdio>
#include <cerrno>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace metafs {

namespace {

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw Error(Errc::Io, "cannot open " + path);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>());
}

} // namespace

PgAccessApi::PgAccessApi(Options opts) {
    storageRoot_ = opts.storageRoot.empty() ? "/var/lib/metafs" : opts.storageRoot;
    authEnabled_ = opts.authEnabled;

    ::umask(::umask(0077));
    if (::mkdir(storageRoot_.c_str(), 0700) != 0 && errno != EEXIST)
        throw Error(Errc::Io, "cannot create storage root " + storageRoot_);

    // Use PostgreSQL database
    auto pgdb = std::make_shared<db::PostgresDatabase>(opts.connectionString);
    items_ = pgdb;
    fts_ = pgdb;
    users_ = pgdb;
    
    // Use local storage for content (files on disk)
    storage_ = std::make_shared<storage::LocalStorage>(storageRoot_);
    crypto_ = std::make_shared<crypto::OpenSslCrypto>();

    access_ = std::make_unique<AccessService>(items_, fts_, storage_, crypto_);
    access_->setUserRepository(users_);
    auto extraction =
        std::make_shared<ExtractionService>(items_, storage_);
    for (auto& ex : extract::makeBuiltInExtractors())
        extraction->registerExtractor(ex);
    for (auto& ex : extract::loadCommandExtractors(storageRoot_ +
                                                   "/extractors.json"))
        extraction->registerExtractor(ex);
    access_->setExtractionService(extraction);
    // Thumbnails (spec handbook 9, `thumb.*`): built-in image handler,
    // generated on every image write and lazily on first request.
    auto thumbs = std::make_shared<ThumbService>(
        items_, storage_, thumb::makeBuiltInThumbGenerator());
    access_->setThumbService(thumbs);
    access_->setGeoLookup(geo::makeGeonamesLookup(storageRoot_ +
                                                  "/cities500.txt"));
    auto triggers = std::make_shared<TriggerService>();
    for (auto& t : trigger::loadCommandTriggers(storageRoot_ +
                                                "/triggers.json"))
        triggers->registerTrigger(t);
    access_->setTriggerService(triggers);
    access_->setArchiveService(
        std::make_shared<ArchiveService>(items_, storage_));

    auto authenticator =
        std::make_shared<auth::SqlAuthenticator>(users_, crypto_);
    auth_ = std::make_unique<AuthService>(authenticator, users_, crypto_);

    // Local mode: the effective OS user is the user (security plan §2).
    const char* user = ::getenv("USER");
    ambientUsername_ = user ? user : "local";
}

AuthContext PgAccessApi::ambientContext() const {
    AuthContext ctx;
    ctx.userId = ambientUserId_;
    ctx.username = ambientUsername_;
    ctx.isAdmin = true;  // local mode: the OS user has full access
    return ctx;
}

// ---- volumes ----

Json PgAccessApi::volumesList() { return access_->volumesList(); }

Json PgAccessApi::volumeCreate(const std::string& name) {
    return access_->volumeCreate(ambientContext(), name);
}

bool PgAccessApi::volumeDrop(const std::string& name) {
    return access_->volumeDrop(ambientContext(), name);
}

Json PgAccessApi::volumeInfo(const std::string& name) {
    return access_->volumeInfo(ambientContext(), name);
}
Json PgAccessApi::volumeGrantAdd(const std::string& name,
                                 const std::string& username,
                                 bool readWrite) {
    return access_->volumeGrantAdd(ambientContext(), name, username,
                                   readWrite);
}
bool PgAccessApi::volumeGrantRevoke(const std::string& name,
                                    const std::string& username) {
    return access_->volumeGrantRevoke(ambientContext(), name, username);
}
Json PgAccessApi::volumeGrants(const std::string& name) {
    return access_->volumeGrants(ambientContext(), name);
}
Json PgAccessApi::volumeIndexAdd(const std::string& vol, const std::string& key) {
    return access_->volumeIndexAdd(ambientContext(), vol, key);
}
Json PgAccessApi::volumeIndexDrop(const std::string& vol, const std::string& key) {
    return access_->volumeIndexDrop(ambientContext(), vol, key);
}
Json PgAccessApi::volumeIndexList(const std::string& vol) {
    return access_->volumeIndexList(ambientContext(), vol);
}
Json PgAccessApi::searchSave(const std::string& vol, const std::string& name,
                    const Json& query, const std::string& sortKey,
                    bool descending) {
    return access_->searchSave(ambientContext(), vol, name, query, sortKey,
                               descending);
}
bool PgAccessApi::searchDelete(const std::string& vol, const std::string& name) {
    return access_->searchDelete(ambientContext(), vol, name);
}
Json PgAccessApi::searchList(const std::string& vol) {
    return access_->searchList(ambientContext(), vol);
}
Json PgAccessApi::searchRun(const std::string& vol, const std::string& name,
                  int64_t skip, int64_t limit) {
    return access_->searchRun(ambientContext(), vol, name, skip, limit);
}

// ---- items ----

Json PgAccessApi::itemPut(const std::string& vol, const std::string& name,
                         const std::string& parentUid,
                         const std::string& srcPath) {
    auto data = readFile(srcPath);
    return access_->itemPut(ambientContext(), vol, parentUid, name,
                            data.data(), static_cast<int64_t>(data.size()),
                            "");
}

Json PgAccessApi::itemPutData(const std::string& vol,
                             const std::string& name,
                             const std::string& parentUid, const char* data,
                             size_t len) {
    return access_->itemPut(ambientContext(), vol, parentUid, name,
                            reinterpret_cast<const uint8_t*>(data),
                            static_cast<int64_t>(len), "");
}

bool PgAccessApi::itemGet(const std::string& vol, const std::string& uid,
                         const std::string& dstPath) {
    return access_->itemGet(ambientContext(), vol, uid, dstPath);
}

bool PgAccessApi::itemGetContent(
    const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    return access_->itemGetContent(ambientContext(), vol, uid, sink);
}

Json PgAccessApi::itemMeta(const std::string& vol, const std::string& uid) {
    return access_->itemMeta(ambientContext(), vol, uid);
}

Json PgAccessApi::itemMetaSet(const std::string& vol, const std::string& uid,
                             const Json& patch,
                             const std::vector<std::string>& removeKeys,
                             int64_t expectVersion) {
    return access_->itemMetaSet(ambientContext(), vol, uid, patch, removeKeys,
                                expectVersion);
}

Json PgAccessApi::itemList(const std::string& vol, const std::string& parentUid) {
    return access_->itemList(ambientContext(), vol, parentUid);
}

Json PgAccessApi::itemFind(const std::string& vol, const Json& query,
                          const std::string& sortKey, bool descending,
                          int64_t skip, int64_t limit) {
    return access_->itemFind(ambientContext(), vol, query, sortKey,
                             descending, skip, limit);
}

Json PgAccessApi::itemFullTextSearch(const std::string& vol,
                                    const std::string& term) {
    return access_->itemFullTextSearch(ambientContext(), vol, term);
}

bool PgAccessApi::itemRm(const std::string& vol, const std::string& uid) {
    return access_->itemRm(ambientContext(), vol, uid);
}

bool PgAccessApi::itemUndelete(const std::string& vol, const std::string& uid) {
    return access_->itemUndelete(ambientContext(), vol, uid);
}

bool PgAccessApi::itemPurge(const std::string& vol, const std::string& uid) {
    return access_->itemPurge(ambientContext(), vol, uid);
}

Json PgAccessApi::itemTrash(const std::string& vol) {
    return access_->itemTrash(ambientContext(), vol);
}

Json PgAccessApi::itemCopy(const std::string& vol, const std::string& uid,
                          const std::string& newName,
                          const std::string& newParentUid) {
    return access_->itemCopy(ambientContext(), vol, uid, newName, newParentUid);
}

Json PgAccessApi::itemDuplicates(const std::string& vol) {
    return access_->itemDuplicates(ambientContext(), vol);
}

Json PgAccessApi::itemHistogram(const std::string& vol, const std::string& key,
                               double rangeStart, double rangeEnd,
                               int64_t buckets) {
    return access_->itemHistogram(ambientContext(), vol, key, rangeStart,
                                   rangeEnd, buckets);
}
Json PgAccessApi::itemAggregate(const std::string& vol, const Json& pipeline) {
    return access_->itemAggregate(ambientContext(), vol, pipeline);
}

Json PgAccessApi::itemAnalyze(const std::string& vol,
                              const std::string& uid) {
    return access_->itemAnalyze(ambientContext(), vol, uid);
}

Json PgAccessApi::itemCite(const std::string& vol, const std::string& uid,
                           const std::string& identifier) {
    return access_->itemCite(ambientContext(), vol, uid, identifier);
}

Json PgAccessApi::itemCollect(const std::string& vol,
                              const std::string& uid,
                              const std::vector<std::string>& targets) {
    return access_->itemCollect(ambientContext(), vol, uid, targets);
}

Json PgAccessApi::itemUncollect(const std::string& vol,
                                 const std::string& uid,
                                 const std::vector<std::string>& targets) {
    return access_->itemUncollect(ambientContext(), vol, uid, targets);
}

Json PgAccessApi::itemCollection(const std::string& vol,
                                 const std::string& uid) {
    return access_->itemCollection(ambientContext(), vol, uid);
}

Json PgAccessApi::itemRename(const std::string& vol, const std::string& uid,
                            const std::string& newName) {
    return access_->itemRename(ambientContext(), vol, uid, newName);
}

Json PgAccessApi::itemMove(const std::string& vol, const std::string& uid,
                          const std::string& newParentUid) {
    return access_->itemMove(ambientContext(), vol, uid, newParentUid);
}

Json PgAccessApi::itemVersions(const std::string& vol,
                               const std::string& uid) {
    return access_->itemVersions(ambientContext(), vol, uid);
}

Json PgAccessApi::itemRelate(const std::string& vol, const std::string& uid,
                              const std::vector<std::string>& targets) {
    return access_->itemRelate(ambientContext(), vol, uid, targets);
}

Json PgAccessApi::itemUnrelate(const std::string& vol,
                               const std::string& uid,
                               const std::vector<std::string>& targets) {
    return access_->itemUnrelate(ambientContext(), vol, uid, targets);
}

Json PgAccessApi::itemRelated(const std::string& vol,
                              const std::string& uid) {
    return access_->itemRelated(ambientContext(), vol, uid);
}

Json PgAccessApi::itemExportCitation(const std::string& vol,
                                     const std::vector<std::string>& uids,
                                     const std::string& format) {
    return access_->itemExportCitation(ambientContext(), vol, uids, format);
}

Json PgAccessApi::itemMkdir(const std::string& vol, const std::string& name,
                           const std::string& parentUid) {
    return access_->itemPutFolder(ambientContext(), vol, parentUid, name);
}

// ---- maintenance ----

Json PgAccessApi::fsck(const std::string& vol,
                      const std::vector<std::string>& passes) {
    return access_->fsck(ambientContext(), vol, passes);
}

Json PgAccessApi::fsinfo(const std::string& vol) {
    return access_->fsinfo(ambientContext(), vol);
}

// ---- metadata extraction ----

Json PgAccessApi::itemExtract(const std::string& vol, bool all,
                              const std::vector<std::string>& uids) {
    return access_->itemExtract(ambientContext(), vol, all, uids);
}

// ---- thumbnails ----
bool PgAccessApi::itemThumb(
    const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    return access_->itemThumb(ambientContext(), vol, uid, sink);
}

Json PgAccessApi::archiveCreate(const std::string& vol,
                                const std::string& path,
                                const std::vector<std::string>& uids,
                                bool verbose, bool compressed) {
    return access_->archiveCreate(ambientContext(), vol, path, uids, verbose,
                                  compressed);
}
Json PgAccessApi::archiveAdd(const std::string& vol,
                             const std::string& path,
                             const std::vector<std::string>& uids,
                             bool verbose, bool compressed) {
    return access_->archiveAdd(ambientContext(), vol, path, uids, verbose,
                               compressed);
}
Json PgAccessApi::archiveToc(const std::string& path) {
    return access_->archiveToc(ambientContext(), path);
}
Json PgAccessApi::archiveExtract(const std::string& vol,
                                 const std::string& path,
                                 const std::string& parentUid) {
    return access_->archiveExtract(ambientContext(), vol, path, parentUid);
}
Json PgAccessApi::itemTrigger(const std::string& vol,
                              const std::string& handler,
                              const std::string& event,
                              const std::string& uid) {
    return access_->itemTrigger(ambientContext(), vol, handler, event, uid);
}
Json PgAccessApi::triggersReport() { return access_->triggersReport(); }
Json PgAccessApi::itemThumbs(const std::string& vol, bool all,
                                 const std::vector<std::string>& uids) {
    return access_->itemThumbs(ambientContext(), vol, all, uids);
}

// ---- auth ----

Json PgAccessApi::authRegister(const std::string& username,
                             const std::string& secret, bool admin) {
    if (!authEnabled_) {
        throw Error(Errc::Invalid, "auth not enabled in local mode "
                                   "(the OS user is the user)");
    }
    return auth_->registerUser(username, secret, admin);
}

Json PgAccessApi::userQuota(const std::string& username) {
    return access_->userQuota(ambientContext(), username);
}

Json PgAccessApi::userQuotaSet(const std::string& username, int64_t quota) {
    return access_->userQuotaSet(ambientContext(), username, quota);
}

Json PgAccessApi::authLogin(const std::string& username,
                           const std::string& secret) {
    if (!authEnabled_) {
        throw Error(Errc::Invalid, "auth not enabled in local mode "
                                   "(the OS user is the user)");
    }
    return auth_->login(username, secret);
}

bool PgAccessApi::authLogout(const std::string& token) {
    if (!authEnabled_) return false;
    return auth_->logout(token);
}

Json PgAccessApi::authVerify(const std::string& token) {
    if (!authEnabled_) {
        throw Error(Errc::AuthRequired, "auth not enabled in local mode");
    }
    return auth_->verify(token);
}

} // namespace metafs
