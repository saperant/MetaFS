#include "accessapi/LocalAccessApi.hpp"

#include "adapters/extractors/CommandCitationProvider.hpp"
#include "adapters/extractors/CommandSemanticsProvider.hpp"
#include "adapters/compress/ZlibCompressor.hpp"
#include "adapters/extractors/BuiltInAudioFormats.hpp"
#include "adapters/extractors/BuiltInTextProviders.hpp"
#include "adapters/extractors/CommandTextProvider.hpp"
#include "adapters/extractors/BuiltInExtractors.hpp"
#include "adapters/extractors/BuiltInTextSemantics.hpp"
#include "adapters/geo/GeonamesLookup.hpp"
#include "adapters/geo/NominatimLookup.hpp"
#include "adapters/triggers/CommandTriggers.hpp"
#include "core/usecases/ArchiveService.hpp"
#include "core/usecases/TriggerService.hpp"
#include "adapters/thumbs/BuiltInThumbs.hpp"
#include "adapters/thumbs/CommandPosterProvider.hpp"
#include "core/usecases/ThumbService.hpp"
#include "adapters/localstorage/LocalStorage.hpp"
#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "adapters/sqlauth/SqlAuthenticator.hpp"
#include "adapters/sqlitedb/SqliteDatabase.hpp"

#include <cstdio>
#include <cstdlib>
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

LocalAccessApi::LocalAccessApi(Options opts) {
    storageRoot_ = opts.root.empty() ? "/var/lib/metafs" : opts.root;
    std::string dbPath =
        opts.dbPath.empty() ? storageRoot_ + "/metafs.db" : opts.dbPath;
    authEnabled_ = opts.authEnabled;

    ::umask(::umask(0077));
    if (::mkdir(storageRoot_.c_str(), 0700) != 0 && errno != EEXIST)
        throw Error(Errc::Io, "cannot create storage root " + storageRoot_);

    auto sqlite = std::make_shared<db::SqliteDatabase>(dbPath);
    items_ = sqlite;
    fts_ = sqlite;
    users_ = sqlite;
    storage_ = std::make_shared<storage::LocalStorage>(storageRoot_);
    crypto_ = std::make_shared<crypto::OpenSslCrypto>();

    access_ = std::make_unique<AccessService>(items_, fts_, storage_, crypto_);
    access_->setUserRepository(users_);

    // Metadata extractors: built-in handlers + command plugins from
    // <root>/extractors.json (spec handbook 9). Runs on every write.
    auto extraction =
        std::make_shared<ExtractionService>(items_, storage_);
    for (auto& ex : extract::makeBuiltInExtractors())
        extraction->registerExtractor(ex);
    for (auto& ex : extract::makeAudioFormatExtractors())
        extraction->registerExtractor(ex);
    for (auto& ex : extract::loadCommandExtractors(storageRoot_ +
                                                   "/extractors.json"))
        extraction->registerExtractor(ex);
    access_->setExtractionService(extraction);
    // Full-text beyond plain text (personas P2 12): the admin-configured
    // external text command (METAFS_TEXT_CMD) first, then the built-in
    // PDF (pdftotext) and EPUB (unzip) providers when installed.
    access_->setTextProvider(
        extract::defaultTextProviders(extract::textProviderFromEnv()));
    if (auto sp = extract::semanticsProviderFromEnv())
        access_->setSemanticsProvider(sp);
    access_->setBuiltinSemanticsProvider(
        std::make_shared<extract::BuiltInTextSemantics>());
    if (auto cp = extract::citationProviderFromEnv())
        access_->setCitationProvider(cp);
    // Thumbnails (spec handbook 9, `thumb.*`): built-in image handler,
    // generated on every image write and lazily on first request.
    auto thumbs = std::make_shared<ThumbService>(
        items_, storage_, thumb::makeBuiltInThumbGenerator());
    const char* square = std::getenv("METAFS_THUMB_SQUARE");
    if (square && *square && *square != '0')
        thumbs->setPadToSquare(true);
    if (auto pp = thumb::posterProviderFromEnv())
        thumbs->setPosterProvider(pp);
    access_->setThumbService(thumbs);
    // Location lookup (spec quickreference "Location/GPS"): a cities500
    // dump at <root>/cities500.txt when present, built-in fallback
    // cities otherwise. METAFS_GEOCODER=nominatim switches to online
    // reverse geocoding (cached, local dump still the fallback).
    access_->setGeoLookup(geo::makeGeoLookup(storageRoot_));
    // Generalized trigger system (spec programming guide 1.1):
    // external-command plugins from <root>/triggers.json.
    auto triggers = std::make_shared<TriggerService>();
    for (auto& t : trigger::loadCommandTriggers(storageRoot_ +
                                                "/triggers.json"))
        triggers->registerTrigger(t);
    access_->setTriggerService(triggers);
    // marc archive format (spec quickreference): off-volume backup and
    // the migration path between databases.
    auto archive = std::make_shared<ArchiveService>(items_, storage_);
    if (auto zc = compress::makeZlibCompressor())
        archive->setCompressor(zc);  // marc +z (US-39)
    access_->setArchiveService(archive);

    auto authenticator =
        std::make_shared<auth::SqlAuthenticator>(users_, crypto_);
    auth_ = std::make_unique<AuthService>(authenticator, users_, crypto_);

    // Local mode: the effective OS user is the user (security plan §2).
    const char* user = ::getenv("USER");
    ambientUsername_ = user ? user : "local";
}

AuthContext LocalAccessApi::ambientContext() const {
    AuthContext ctx;
    ctx.userId = ambientUserId_;
    ctx.username = ambientUsername_;
    ctx.isAdmin = true;  // local mode: the OS user has full access
    return ctx;
}

// ---- volumes ----

Json LocalAccessApi::volumesList() { return access_->volumesList(); }

Json LocalAccessApi::volumeCreate(const std::string& name) {
    return access_->volumeCreate(ambientContext(), name);
}

bool LocalAccessApi::volumeDrop(const std::string& name) {
    return access_->volumeDrop(ambientContext(), name);
}

Json LocalAccessApi::volumeInfo(const std::string& name) {
    return access_->volumeInfo(ambientContext(), name);
}
Json LocalAccessApi::volumeGrantAdd(const std::string& name,
                                   const std::string& username,
                                   bool readWrite) {
    return access_->volumeGrantAdd(ambientContext(), name, username,
                                   readWrite);
}
bool LocalAccessApi::volumeGrantRevoke(const std::string& name,
                                       const std::string& username) {
    return access_->volumeGrantRevoke(ambientContext(), name, username);
}
Json LocalAccessApi::volumeGrants(const std::string& name) {
    return access_->volumeGrants(ambientContext(), name);
}
Json LocalAccessApi::volumeIndexAdd(const std::string& vol, const std::string& key) {
    return access_->volumeIndexAdd(ambientContext(), vol, key);
}
Json LocalAccessApi::volumeIndexDrop(const std::string& vol, const std::string& key) {
    return access_->volumeIndexDrop(ambientContext(), vol, key);
}
Json LocalAccessApi::volumeIndexList(const std::string& vol) {
    return access_->volumeIndexList(ambientContext(), vol);
}
Json LocalAccessApi::searchSave(const std::string& vol, const std::string& name,
                    const Json& query, const std::string& sortKey,
                    bool descending) {
    return access_->searchSave(ambientContext(), vol, name, query, sortKey,
                               descending);
}
bool LocalAccessApi::searchDelete(const std::string& vol, const std::string& name) {
    return access_->searchDelete(ambientContext(), vol, name);
}
Json LocalAccessApi::searchList(const std::string& vol) {
    return access_->searchList(ambientContext(), vol);
}
Json LocalAccessApi::searchRun(const std::string& vol, const std::string& name,
                  int64_t skip, int64_t limit) {
    return access_->searchRun(ambientContext(), vol, name, skip, limit);
}

// ---- items ----

Json LocalAccessApi::itemPut(const std::string& vol, const std::string& name,
                             const std::string& parentUid,
                             const std::string& srcPath) {
    auto data = readFile(srcPath);
    return access_->itemPut(ambientContext(), vol, parentUid, name,
                            data.data(), static_cast<int64_t>(data.size()),
                            "");
}

Json LocalAccessApi::itemPutData(const std::string& vol,
                                 const std::string& name,
                                 const std::string& parentUid, const char* data,
                                 size_t len) {
    return access_->itemPut(ambientContext(), vol, parentUid, name,
                            reinterpret_cast<const uint8_t*>(data),
                            static_cast<int64_t>(len), "");
}

bool LocalAccessApi::itemGet(const std::string& vol, const std::string& uid,
                             const std::string& dstPath) {
    return access_->itemGet(ambientContext(), vol, uid, dstPath);
}

bool LocalAccessApi::itemGetContent(
    const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    return access_->itemGetContent(ambientContext(), vol, uid, sink);
}

Json LocalAccessApi::itemMeta(const std::string& vol, const std::string& uid) {
    return access_->itemMeta(ambientContext(), vol, uid);
}

Json LocalAccessApi::itemMetaSet(const std::string& vol,
                                 const std::string& uid, const Json& patch,
                                 const std::vector<std::string>& removeKeys,
                                 int64_t expectVersion) {
    return access_->itemMetaSet(ambientContext(), vol, uid, patch, removeKeys,
                                expectVersion);
}

Json LocalAccessApi::itemList(const std::string& vol,
                              const std::string& parentUid) {
    return access_->itemList(ambientContext(), vol, parentUid);
}

Json LocalAccessApi::itemFind(const std::string& vol, const Json& query,
                              const std::string& sortKey, bool descending,
                              int64_t skip, int64_t limit) {
    return access_->itemFind(ambientContext(), vol, query, sortKey, descending,
                             skip, limit);
}

Json LocalAccessApi::itemFullTextSearch(const std::string& vol,
                                        const std::string& term) {
    return access_->itemFullTextSearch(ambientContext(), vol, term);
}

bool LocalAccessApi::itemRm(const std::string& vol, const std::string& uid) {
    return access_->itemRm(ambientContext(), vol, uid);
}

bool LocalAccessApi::itemUndelete(const std::string& vol,
                                  const std::string& uid) {
    return access_->itemUndelete(ambientContext(), vol, uid);
}

bool LocalAccessApi::itemPurge(const std::string& vol, const std::string& uid) {
    return access_->itemPurge(ambientContext(), vol, uid);
}

Json LocalAccessApi::itemTrash(const std::string& vol) {
    return access_->itemTrash(ambientContext(), vol);
}

Json LocalAccessApi::itemCopy(const std::string& vol, const std::string& uid,
                              const std::string& newName,
                              const std::string& newParentUid) {
    return access_->itemCopy(ambientContext(), vol, uid, newName,
                             newParentUid);
}

Json LocalAccessApi::itemDuplicates(const std::string& vol) {
    return access_->itemDuplicates(ambientContext(), vol);
}

Json LocalAccessApi::itemHistogram(const std::string& vol,
                                    const std::string& key, double rangeStart,
                                    double rangeEnd, int64_t buckets) {
    return access_->itemHistogram(ambientContext(), vol, key, rangeStart,
                                   rangeEnd, buckets);
}
Json LocalAccessApi::itemAnalyze(const std::string& vol,
                                 const std::string& uid) {
    return access_->itemAnalyze(ambientContext(), vol, uid);
}

Json LocalAccessApi::itemCite(const std::string& vol, const std::string& uid,
                              const std::string& identifier) {
    return access_->itemCite(ambientContext(), vol, uid, identifier);
}

Json LocalAccessApi::itemExportCitation(const std::string& vol,
                                        const std::vector<std::string>& uids,
                                        const std::string& format) {
    return access_->itemExportCitation(ambientContext(), vol, uids, format);
}

Json LocalAccessApi::itemAggregate(const std::string& vol, const Json& pipeline) {
    return access_->itemAggregate(ambientContext(), vol, pipeline);
}

Json LocalAccessApi::itemRename(const std::string& vol, const std::string& uid,
                                const std::string& newName) {
    return access_->itemRename(ambientContext(), vol, uid, newName);
}

Json LocalAccessApi::itemMove(const std::string& vol, const std::string& uid,
                              const std::string& newParentUid) {
    return access_->itemMove(ambientContext(), vol, uid, newParentUid);
}

Json LocalAccessApi::itemVersions(const std::string& vol,
                                   const std::string& uid) {
    return access_->itemVersions(ambientContext(), vol, uid);
}

Json LocalAccessApi::itemRelate(const std::string& vol, const std::string& uid,
                                const std::vector<std::string>& targets) {
    return access_->itemRelate(ambientContext(), vol, uid, targets);
}

Json LocalAccessApi::itemUnrelate(const std::string& vol,
                                  const std::string& uid,
                                  const std::vector<std::string>& targets) {
    return access_->itemUnrelate(ambientContext(), vol, uid, targets);
}

Json LocalAccessApi::itemRelated(const std::string& vol,
                                 const std::string& uid) {
    return access_->itemRelated(ambientContext(), vol, uid);
}

Json LocalAccessApi::itemCollect(const std::string& vol,
                                 const std::string& uid,
                                 const std::vector<std::string>& targets) {
    return access_->itemCollect(ambientContext(), vol, uid, targets);
}

Json LocalAccessApi::itemUncollect(const std::string& vol,
                                   const std::string& uid,
                                   const std::vector<std::string>& targets) {
    return access_->itemUncollect(ambientContext(), vol, uid, targets);
}

Json LocalAccessApi::itemCollection(const std::string& vol,
                                    const std::string& uid) {
    return access_->itemCollection(ambientContext(), vol, uid);
}

Json LocalAccessApi::itemMkdir(const std::string& vol, const std::string& name,
                               const std::string& parentUid) {
    return access_->itemPutFolder(ambientContext(), vol, parentUid, name);
}

// ---- maintenance ----

Json LocalAccessApi::fsck(const std::string& vol,
                           const std::vector<std::string>& passes) {
    return access_->fsck(ambientContext(), vol, passes);
}

Json LocalAccessApi::fsinfo(const std::string& vol) {
    return access_->fsinfo(ambientContext(), vol);
}

// ---- metadata extraction ----

Json LocalAccessApi::itemExtract(const std::string& vol, bool all,
                                 const std::vector<std::string>& uids) {
    return access_->itemExtract(ambientContext(), vol, all, uids);
}

// ---- thumbnails ----
bool LocalAccessApi::itemThumb(
    const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    return access_->itemThumb(ambientContext(), vol, uid, sink);
}

Json LocalAccessApi::archiveCreate(const std::string& vol,
                                  const std::string& path,
                                  const std::vector<std::string>& uids,
                                  bool verbose, bool compressed) {
    return access_->archiveCreate(ambientContext(), vol, path, uids, verbose,
                                  compressed);
}
Json LocalAccessApi::archiveAdd(const std::string& vol,
                                const std::string& path,
                                const std::vector<std::string>& uids,
                                bool verbose, bool compressed) {
    return access_->archiveAdd(ambientContext(), vol, path, uids, verbose,
                               compressed);
}
Json LocalAccessApi::archiveToc(const std::string& path) {
    return access_->archiveToc(ambientContext(), path);
}
Json LocalAccessApi::archiveExtract(const std::string& vol,
                                    const std::string& path,
                                    const std::string& parentUid) {
    return access_->archiveExtract(ambientContext(), vol, path, parentUid);
}
Json LocalAccessApi::itemTrigger(const std::string& vol,
                                const std::string& handler,
                                const std::string& event,
                                const std::string& uid) {
    return access_->itemTrigger(ambientContext(), vol, handler, event, uid);
}
Json LocalAccessApi::triggersReport() {
    return access_->triggersReport();
}
Json LocalAccessApi::itemThumbs(const std::string& vol, bool all,
                                 const std::vector<std::string>& uids) {
    return access_->itemThumbs(ambientContext(), vol, all, uids);
}

// ---- per-user quota / space accounting ----

Json LocalAccessApi::userQuota(const std::string& username) {
    return access_->userQuota(ambientContext(), username);
}

Json LocalAccessApi::userQuotaSet(const std::string& username,
                                  int64_t quota) {
    return access_->userQuotaSet(ambientContext(), username, quota);
}

// ---- auth ----

Json LocalAccessApi::authRegister(const std::string& username,
                                  const std::string& secret, bool admin) {
    if (!authEnabled_)
        throw Error(Errc::Invalid,
                    "auth not enabled in local mode (the OS user is the user)");
    return auth_->registerUser(username, secret, admin);
}

Json LocalAccessApi::authLogin(const std::string& username,
                               const std::string& secret) {
    if (!authEnabled_)
        throw Error(Errc::Invalid,
                    "auth not enabled in local mode (the OS user is the user)");
    return auth_->login(username, secret);
}

bool LocalAccessApi::authLogout(const std::string& token) {
    if (!authEnabled_) return false;
    return auth_->logout(token);
}

Json LocalAccessApi::authVerify(const std::string& token) {
    if (!authEnabled_)
        throw Error(Errc::AuthRequired, "auth not enabled in local mode");
    return auth_->verify(token);
}

} // namespace metafs
