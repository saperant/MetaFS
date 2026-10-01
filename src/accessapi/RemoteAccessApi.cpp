#include "accessapi/RemoteAccessApi.hpp"

#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "core/entities/Errors.hpp"

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

namespace metafs {

namespace {

constexpr uint32_t kMaxMessage = 16u * 1024u * 1024u;  // security plan §4

bool sendAll(int fd, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = ::send(fd, data + off, len - off, 0);
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}

bool sendMsg(int fd, const std::string& payload) {
    uint64_t len = payload.size();
    char header[8];
    for (int i = 0; i < 8; ++i)
        header[i] = static_cast<char>((len >> (8 * (7 - i))) & 0xFF);
    return sendAll(fd, header, 8) && sendAll(fd, payload.data(), payload.size());
}

bool readN(int fd, char* buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = ::recv(fd, buf + off, len - off, 0);
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}

bool readMsg(int fd, std::string& out) {
    char header[8];
    if (!readN(fd, header, 8)) return false;
    uint64_t len = 0;
    for (char c : header) len = (len << 8) | static_cast<uint8_t>(c);
    if (len > kMaxMessage) return false;
    out.resize(static_cast<size_t>(len));
    if (len > 0 && !readN(fd, out.data(), static_cast<size_t>(len)))
        return false;
    return true;
}

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw Error(Errc::Io, "cannot open " + path);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>());
}

Json argsWithToken(const Json& args, const std::string& token) {
    Json out = args.isObject() ? args : Json::makeObject();
    if (!token.empty()) out.set("token", token);
    return out;
}

} // namespace

RemoteAccessApi::RemoteAccessApi(std::string host, uint16_t port)
    : host_(std::move(host)), port_(port) {}

RemoteAccessApi::~RemoteAccessApi() {
    if (fd_ >= 0) ::close(fd_);
}

void RemoteAccessApi::ensureConnected() {
    if (fd_ >= 0) return;
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    int rc = ::getaddrinfo(host_.c_str(), std::to_string(port_).c_str(),
                           &hints, &res);
    if (rc != 0 || !res)
        throw Error(Errc::Io, "cannot resolve " + host_);
    int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0 || ::connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        ::freeaddrinfo(res);
        if (fd >= 0) ::close(fd);
        throw Error(Errc::Io, "cannot connect to " + host_ + ":" +
                                  std::to_string(port_));
    }
    ::freeaddrinfo(res);
    fd_ = fd;
}

Json RemoteAccessApi::call(const std::string& method, const Json& args) {
    std::lock_guard<std::mutex> lock(mu_);
    ensureConnected();
    Json req = Json::makeObject();
    req.set("method", method);
    req.set("args", argsWithToken(args, token_));
    if (!sendMsg(fd_, req.dump())) {
        ::close(fd_);
        fd_ = -1;
        throw Error(Errc::Io, "connection lost");
    }
    std::string raw;
    if (!readMsg(fd_, raw)) {
        ::close(fd_);
        fd_ = -1;
        throw Error(Errc::Io, "connection lost");
    }
    Json resp = Json::parse(raw);
    return resp;
}

Json RemoteAccessApi::callChecked(const std::string& method,
                                  const Json& args) {
    Json resp = call(method, args);
    if (resp.get("error").isString())
        throw Error(Errc::Io, resp.get("error").asString());
    if (resp.get("code").isString()) {
        std::string code = resp.get("code").asString();
        if (code != "ok")
            throw Error(Errc::Io, resp.get("message").asString(code));
    }
    return resp.get("result");
}

bool RemoteAccessApi::boolCall(const std::string& method, const Json& args) {
    Json result = callChecked(method, args);
    return result.asBool(false);
}

// ---- volumes ----

Json RemoteAccessApi::volumesList() {
    return callChecked("volumes.list", Json::makeObject());
}

Json RemoteAccessApi::volumeCreate(const std::string& name) {
    Json args = Json::makeObject();
    args.set("name", name);
    return callChecked("volume.create", args);
}

bool RemoteAccessApi::volumeDrop(const std::string& name) {
    Json args = Json::makeObject();
    args.set("name", name);
    return boolCall("volume.drop", args);
}

Json RemoteAccessApi::volumeInfo(const std::string& name) {
    Json args = Json::makeObject();
    args.set("name", name);
    return callChecked("volume.info", args);
}
Json RemoteAccessApi::volumeGrantAdd(const std::string& name,
                                     const std::string& username,
                                     bool readWrite) {
    Json args = Json::makeObject();
    args.set("name", name);
    args.set("username", username);
    args.set("readWrite", readWrite);
    return callChecked("volume.grantAdd", args);
}
bool RemoteAccessApi::volumeGrantRevoke(const std::string& name,
                                        const std::string& username) {
    Json args = Json::makeObject();
    args.set("name", name);
    args.set("username", username);
    return boolCall("volume.grantRevoke", args);
}
Json RemoteAccessApi::volumeGrants(const std::string& name) {
    Json args = Json::makeObject();
    args.set("name", name);
    return callChecked("volume.grants", args);
}
Json RemoteAccessApi::volumeIndexAdd(const std::string& vol,
                                     const std::string& key) {
    Json args = Json::makeObject();
    args.set("name", vol);
    args.set("key", key);
    return callChecked("volume.indexAdd", args);
}
Json RemoteAccessApi::volumeIndexDrop(const std::string& vol,
                                      const std::string& key) {
    Json args = Json::makeObject();
    args.set("name", vol);
    args.set("key", key);
    return callChecked("volume.indexDrop", args);
}
Json RemoteAccessApi::volumeIndexList(const std::string& vol) {
    Json args = Json::makeObject();
    args.set("name", vol);
    return callChecked("volume.indexList", args);
}
Json RemoteAccessApi::searchSave(const std::string& vol,
                                 const std::string& name,
                                 const Json& query,
                                 const std::string& sortKey,
                                 bool descending) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("name", name);
    args.set("query", query);
    args.set("sort", sortKey);
    args.set("descending", descending);
    return callChecked("search.save", args);
}
bool RemoteAccessApi::searchDelete(const std::string& vol,
                                   const std::string& name) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("name", name);
    return boolCall("search.delete", args);
}
Json RemoteAccessApi::searchList(const std::string& vol) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    return callChecked("search.list", args);
}
Json RemoteAccessApi::searchRun(const std::string& vol,
                               const std::string& name, int64_t skip,
                               int64_t limit) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("name", name);
    args.set("skip", static_cast<double>(skip));
    args.set("limit", static_cast<double>(limit));
    return callChecked("search.run", args);
}

// ---- items ----

Json RemoteAccessApi::itemPut(const std::string& vol, const std::string& name,
                              const std::string& parentUid,
                              const std::string& srcPath) {
    auto data = readFile(srcPath);
    return itemPutData(vol, name, parentUid,
                       reinterpret_cast<const char*>(data.data()),
                       data.size());
}

Json RemoteAccessApi::itemPutData(const std::string& vol,
                                  const std::string& name,
                                  const std::string& parentUid,
                                  const char* data, size_t len) {
    static crypto::OpenSslCrypto b64;
    std::string raw(data, len);
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("name", name);
    args.set("parent", parentUid);
    args.set("data_b64", b64.base64Encode(raw));
    return callChecked("item.putData", args);
}

bool RemoteAccessApi::itemGetContent(
    const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json result = callChecked("item.getContent", args);
    static crypto::OpenSslCrypto b64;
    std::string decoded;
    if (!b64.base64Decode(result.asString(""), decoded))
        throw Error(Errc::Io, "invalid content payload");
    if (!decoded.empty())
        sink(reinterpret_cast<const uint8_t*>(decoded.data()),
             static_cast<int64_t>(decoded.size()));
    return true;
}

bool RemoteAccessApi::itemGet(const std::string& vol, const std::string& uid,
                              const std::string& dstPath) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json result = callChecked("item.getContent", args);
    static crypto::OpenSslCrypto b64;
    std::string decoded;
    if (!b64.base64Decode(result.asString(""), decoded))
        throw Error(Errc::Io, "invalid content payload");
    std::ofstream f(dstPath, std::ios::binary);
    if (!f) throw Error(Errc::Io, "cannot open " + dstPath);
    f.write(decoded.data(), static_cast<std::streamsize>(decoded.size()));
    return true;
}

Json RemoteAccessApi::itemMeta(const std::string& vol, const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return callChecked("item.meta", args);
}

Json RemoteAccessApi::itemMetaSet(const std::string& vol,
                                  const std::string& uid, const Json& patch,
                                  const std::vector<std::string>& removeKeys,
                                  int64_t expectVersion) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    args.set("patch", patch);
    Json rm = Json::makeArray();
    for (const auto& k : removeKeys) rm.push(k);
    args.set("remove", rm);
    args.set("expectVersion", static_cast<double>(expectVersion));
    return callChecked("item.metaSet", args);
}

Json RemoteAccessApi::itemList(const std::string& vol,
                               const std::string& parentUid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("parent", parentUid);
    return callChecked("item.list", args);
}

Json RemoteAccessApi::itemFind(const std::string& vol, const Json& query,
                               const std::string& sortKey, bool descending,
                               int64_t skip, int64_t limit) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("query", query);
    args.set("sort", sortKey);
    args.set("desc", descending);
    args.set("skip", static_cast<double>(skip));
    args.set("limit", static_cast<double>(limit));
    return callChecked("item.find", args);
}

Json RemoteAccessApi::itemFullTextSearch(const std::string& vol,
                                         const std::string& term) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("term", term);
    return callChecked("item.fts", args);
}

bool RemoteAccessApi::itemRm(const std::string& vol, const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return boolCall("item.rm", args);
}

bool RemoteAccessApi::itemUndelete(const std::string& vol,
                                   const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return boolCall("item.undelete", args);
}

bool RemoteAccessApi::itemPurge(const std::string& vol,
                                const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return boolCall("item.purge", args);
}

Json RemoteAccessApi::itemTrash(const std::string& vol) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    return callChecked("item.trash", args);
}

Json RemoteAccessApi::itemCopy(const std::string& vol, const std::string& uid,
                               const std::string& newName,
                               const std::string& newParentUid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    args.set("newName", newName);
    args.set("newParent", newParentUid);
    return callChecked("item.copy", args);
}

Json RemoteAccessApi::itemDuplicates(const std::string& vol) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    return callChecked("item.duplicates", args);
}

Json RemoteAccessApi::itemHistogram(const std::string& vol,
                                    const std::string& key, double rangeStart,
                                    double rangeEnd, int64_t buckets) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("key", key);
    args.set("rangeStart", rangeStart);
    args.set("rangeEnd", rangeEnd);
    args.set("buckets", static_cast<double>(buckets));
    return callChecked("item.histogram", args);
}
Json RemoteAccessApi::itemAggregate(const std::string& vol,
                                    const Json& pipeline) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("pipeline", pipeline);
    return callChecked("item.aggregate", args);
}

Json RemoteAccessApi::itemAnalyze(const std::string& vol,
                                  const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return callChecked("item.analyze", args);
}

Json RemoteAccessApi::itemCite(const std::string& vol, const std::string& uid,
                               const std::string& identifier) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    args.set("identifier", identifier);
    return callChecked("item.cite", args);
}

Json RemoteAccessApi::itemExportCitation(const std::string& vol,
                                         const std::vector<std::string>& uids,
                                         const std::string& format) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    Json u = Json::makeArray();
    for (const auto& uid : uids) u.push(uid);
    args.set("uids", u);
    args.set("format", format);
    return callChecked("item.exportCitation", args);
}

Json RemoteAccessApi::itemRename(const std::string& vol, const std::string& uid,
                                 const std::string& newName) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    args.set("newName", newName);
    return callChecked("item.rename", args);
}

Json RemoteAccessApi::itemMove(const std::string& vol, const std::string& uid,
                               const std::string& newParentUid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    args.set("newParent", newParentUid);
    return callChecked("item.move", args);
}

Json RemoteAccessApi::itemVersions(const std::string& vol,
                                   const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return callChecked("item.versions", args);
}

Json RemoteAccessApi::itemRelate(const std::string& vol,
                                 const std::string& uid,
                                 const std::vector<std::string>& targets) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json t = Json::makeArray();
    for (const auto& u : targets) t.push(u);
    args.set("targets", t);
    return callChecked("item.relate", args);
}

Json RemoteAccessApi::itemUnrelate(const std::string& vol,
                                   const std::string& uid,
                                   const std::vector<std::string>& targets) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json t = Json::makeArray();
    for (const auto& u : targets) t.push(u);
    args.set("targets", t);
    return callChecked("item.unrelate", args);
}

Json RemoteAccessApi::itemRelated(const std::string& vol,
                                  const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return callChecked("item.related", args);
}

Json RemoteAccessApi::itemCollect(const std::string& vol,
                                  const std::string& uid,
                                  const std::vector<std::string>& targets) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json t = Json::makeArray();
    for (const auto& u : targets) t.push(u);
    args.set("targets", t);
    return callChecked("item.collect", args);
}

Json RemoteAccessApi::itemUncollect(const std::string& vol,
                                    const std::string& uid,
                                    const std::vector<std::string>& targets) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json t = Json::makeArray();
    for (const auto& u : targets) t.push(u);
    args.set("targets", t);
    return callChecked("item.uncollect", args);
}

Json RemoteAccessApi::itemCollection(const std::string& vol,
                                     const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    return callChecked("item.collection", args);
}

Json RemoteAccessApi::itemMkdir(const std::string& vol, const std::string& name,
                                const std::string& parentUid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("name", name);
    args.set("parent", parentUid);
    return callChecked("item.mkdir", args);
}

// ---- maintenance ----

Json RemoteAccessApi::fsck(const std::string& vol,
                           const std::vector<std::string>& passes) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    Json p = Json::makeArray();
    for (const auto& x : passes) p.push(x);
    args.set("passes", p);
    return callChecked("fsck", args);
}

Json RemoteAccessApi::fsinfo(const std::string& vol) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    return callChecked("fsinfo", args);
}

// ---- metadata extraction ----

Json RemoteAccessApi::itemExtract(const std::string& vol, bool all,
                                  const std::vector<std::string>& uids) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("all", all);
    Json arr = Json::makeArray();
    for (const auto& u : uids) arr.push(u);
    args.set("uids", arr);
    return callChecked("item.extract", args);
}

// ---- auth ----

// ---- thumbnails ----
bool RemoteAccessApi::itemThumb(
    const std::string& vol, const std::string& uid,
    const std::function<void(const uint8_t*, int64_t)>& sink) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("uid", uid);
    Json result = callChecked("item.thumb", args);
    if (result.isObject()) {
        // {ok: false} means the item has no decodable thumbnail
        return result.get("ok").asBool(false);
    }
    static crypto::OpenSslCrypto b64;
    std::string decoded;
    if (!b64.base64Decode(result.asString(""), decoded))
        throw Error(Errc::Io, "invalid thumbnail payload");
    if (!decoded.empty())
        sink(reinterpret_cast<const uint8_t*>(decoded.data()),
             static_cast<int64_t>(decoded.size()));
    return true;
}

Json RemoteAccessApi::archiveCreate(const std::string& vol,
                                    const std::string& path,
                                    const std::vector<std::string>& uids,
                                    bool verbose, bool compressed) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("path", path);
    Json arr = Json::makeArray();
    for (const auto& u : uids) arr.push(u);
    args.set("uids", arr);
    args.set("verbose", verbose);
    args.set("compress", compressed);
    return call("archive.create", args);
}
Json RemoteAccessApi::archiveAdd(const std::string& vol,
                                const std::string& path,
                                const std::vector<std::string>& uids,
                                bool verbose, bool compressed) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("path", path);
    Json arr = Json::makeArray();
    for (const auto& u : uids) arr.push(u);
    args.set("uids", arr);
    args.set("verbose", verbose);
    args.set("compress", compressed);
    return call("archive.add", args);
}
Json RemoteAccessApi::archiveToc(const std::string& path) {
    Json args = Json::makeObject();
    args.set("path", path);
    return call("archive.toc", args);
}
Json RemoteAccessApi::archiveExtract(const std::string& vol,
                                     const std::string& path,
                                     const std::string& parentUid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("path", path);
    args.set("parent", parentUid);
    return call("archive.extract", args);
}
Json RemoteAccessApi::itemTrigger(const std::string& vol,
                                  const std::string& handler,
                                  const std::string& event,
                                  const std::string& uid) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("handler", handler);
    args.set("event", event);
    args.set("uid", uid);
    return call("item.trigger", args);
}
Json RemoteAccessApi::triggersReport() {
    return call("triggers.report", Json::makeObject());
}
Json RemoteAccessApi::itemThumbs(const std::string& vol, bool all,
                                  const std::vector<std::string>& uids) {
    Json args = Json::makeObject();
    args.set("vol", vol);
    args.set("all", all);
    Json arr = Json::makeArray();
    for (const auto& u : uids) arr.push(u);
    args.set("uids", arr);
    return callChecked("item.thumbs", args);
}

Json RemoteAccessApi::authRegister(const std::string& username,
                                   const std::string& secret, bool admin) {
    Json args = Json::makeObject();
    args.set("username", username);
    args.set("secret", secret);
    args.set("admin", admin);
    return callChecked("auth.register", args);
}

Json RemoteAccessApi::authLogin(const std::string& username,
                                const std::string& secret) {
    Json args = Json::makeObject();
    args.set("username", username);
    args.set("secret", secret);
    Json result = callChecked("auth.login", args);
    if (result.get("token").isString()) token_ = result.get("token").asString();
    return result;
}

bool RemoteAccessApi::authLogout(const std::string& token) {
    Json args = Json::makeObject();
    args.set("token", token);
    return boolCall("auth.logout", args);
}

Json RemoteAccessApi::userQuota(const std::string& username) {
    Json args = Json::makeObject();
    args.set("username", username);
    return callChecked("user.quota", args);
}

Json RemoteAccessApi::userQuotaSet(const std::string& username,
                                    int64_t quota) {
    Json args = Json::makeObject();
    args.set("username", username);
    args.set("quota", static_cast<double>(quota));
    return callChecked("user.quotaSet", args);
}

Json RemoteAccessApi::authVerify(const std::string& token) {
    Json args = Json::makeObject();
    args.set("token", token);
    return callChecked("auth.verify", args);
}

} // namespace metafs
