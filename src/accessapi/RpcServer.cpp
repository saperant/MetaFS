#include "accessapi/RpcServer.hpp"

#include "adapters/opensslcrypto/OpenSslCrypto.hpp"
#include "core/entities/Errors.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

namespace metafs {

namespace {

constexpr uint64_t kMaxMessage = 16ull * 1024ull * 1024ull;  // security plan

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
    return sendAll(fd, header, 8) &&
           sendAll(fd, payload.data(), payload.size());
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

std::vector<std::string> stringArray(const Json& j) {
    std::vector<std::string> out;
    if (j.isArray())
        for (const auto& e : j.array()) out.push_back(e.asString(""));
    return out;
}

} // namespace

RpcServer::RpcServer(std::shared_ptr<AccessService> access,
                     std::shared_ptr<AuthService> auth, std::string bindAddr,
                     uint16_t port)
    : access_(std::move(access)), auth_(std::move(auth)),
      bindAddr_(std::move(bindAddr)), port_(port) {}

RpcServer::~RpcServer() {
    if (listenFd_ >= 0) ::close(listenFd_);
}

AuthContext RpcServer::requireAuth(const Json& args) {
    std::string token = args.get("token").asString("");
    if (token.empty()) throw Error(Errc::AuthRequired, "authentication required");
    return auth_->contextFor(token);
}

Json RpcServer::handle(const Json& request) {
    Json out = Json::makeObject();
    try {
        std::string method = request.get("method").asString("");
        Json args = request.get("args");
        if (!args.isObject()) args = Json::makeObject();
        Json result = dispatch(method, args);
        out.set("code", "ok");
        out.set("result", result);
    } catch (const Error& e) {
        out.set("code", e.codeName());
        out.set("message", e.what());
    } catch (const std::exception& e) {
        out.set("code", "io");
        out.set("message", e.what());
    }
    return out;
}

Json RpcServer::dispatch(const std::string& method, const Json& args) {
    if (method == "auth.register")
        return auth_->registerUser(args.get("username").asString(),
                                    args.get("secret").asString(),
                                    args.get("admin").asBool(false));
    if (method == "auth.login")
        return auth_->login(args.get("username").asString(),
                            args.get("secret").asString());
    if (method == "auth.logout")
        return Json(auth_->logout(args.get("token").asString()));
    if (method == "auth.verify")
        return auth_->verify(args.get("token").asString());
    AuthContext ctx = requireAuth(args);
    if (method == "user.quota")
        return access_->userQuota(ctx, args.get("username").asString());
    if (method == "user.quotaSet")
        return access_->userQuotaSet(ctx, args.get("username").asString(),
                                     args.get("quota").asInt(-1));

    if (method == "volumes.list") return access_->volumesList();
    if (method == "volume.create")
        return access_->volumeCreate(ctx, args.get("name").asString());
    if (method == "volume.drop")
        return Json(access_->volumeDrop(ctx, args.get("name").asString()));
    if (method == "volume.info")
        return access_->volumeInfo(ctx, args.get("name").asString());
    if (method == "volume.grantAdd")
        return access_->volumeGrantAdd(
            ctx, args.get("name").asString(),
            args.get("username").asString(),
            args.get("readWrite").asBool(false));
    if (method == "volume.grantRevoke")
        return Json(access_->volumeGrantRevoke(
            ctx, args.get("name").asString(),
            args.get("username").asString()));
    if (method == "volume.grants")
        return access_->volumeGrants(ctx, args.get("name").asString());
    if (method == "volume.indexAdd")
        return access_->volumeIndexAdd(ctx, args.get("name").asString(),
                                       args.get("key").asString());
    if (method == "volume.indexDrop")
        return access_->volumeIndexDrop(ctx, args.get("name").asString(),
                                        args.get("key").asString());
    if (method == "volume.indexList")
        return access_->volumeIndexList(ctx, args.get("name").asString());
    if (method == "search.save")
        return access_->searchSave(
            ctx, args.get("vol").asString(), args.get("name").asString(),
            args.get("query"), args.get("sort").asString(),
            args.get("descending").asBool(false));
    if (method == "search.delete")
        return Json(access_->searchDelete(
            ctx, args.get("vol").asString(), args.get("name").asString()));
    if (method == "search.list")
        return access_->searchList(ctx, args.get("vol").asString());
    if (method == "search.run")
        return access_->searchRun(ctx, args.get("vol").asString(),
                                  args.get("name").asString(),
                                  args.get("skip").asInt(0),
                                  args.get("limit").asInt(-1));

    std::string vol = args.get("vol").asString();
    if (method == "item.putData") {
        static crypto::OpenSslCrypto b64;
        std::string raw;
        if (!b64.base64Decode(args.get("data_b64").asString(""), raw))
            throw Error(Errc::Invalid, "bad data payload");
        return access_->itemPut(ctx, vol, args.get("parent").asString("0"),
                                args.get("name").asString(),
                                reinterpret_cast<const uint8_t*>(raw.data()),
                                static_cast<int64_t>(raw.size()), "");
    }
    if (method == "item.getContent") {
        std::string uid = args.get("uid").asString();
        // stream to memory and base64 for the response
        std::string tmp = "/tmp/metafs-fetch." +
                          std::to_string(::getpid()) + "." +
                          std::to_string(::rand());
        access_->itemGet(ctx, vol, uid, tmp);
        std::FILE* f = std::fopen(tmp.c_str(), "rb");
        if (!f) throw Error(Errc::Io, "cannot read back content");
        std::string data;
        char buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
            data.append(buf, buf + n);
        std::fclose(f);
        ::unlink(tmp.c_str());
        static crypto::OpenSslCrypto b64;
        return Json(b64.base64Encode(data));
    }
    if (method == "item.meta")
        return access_->itemMeta(ctx, vol, args.get("uid").asString());
    if (method == "item.metaSet")
        return access_->itemMetaSet(ctx, vol, args.get("uid").asString(),
                                    args.get("patch"),
                                    stringArray(args.get("remove")),
                                    args.get("expectVersion").asInt(0));
    if (method == "item.list")
        return access_->itemList(ctx, vol, args.get("parent").asString("0"));
    if (method == "item.find")
        return access_->itemFind(ctx, vol, args.get("query"),
                                 args.get("sort").asString(),
                                 args.get("desc").asBool(false),
                                 args.get("skip").asInt(0),
                                 args.get("limit").asInt(-1));
    if (method == "item.fts")
        return access_->itemFullTextSearch(ctx, vol,
                                           args.get("term").asString());
    if (method == "item.rm")
        return Json(access_->itemRm(ctx, vol, args.get("uid").asString()));
    if (method == "item.undelete")
        return Json(
            access_->itemUndelete(ctx, vol, args.get("uid").asString()));
    if (method == "item.purge")
        return Json(access_->itemPurge(ctx, vol, args.get("uid").asString()));
    if (method == "item.trash") return access_->itemTrash(ctx, vol);
    if (method == "item.copy")
        return access_->itemCopy(ctx, vol, args.get("uid").asString(),
                                 args.get("newName").asString(),
                                 args.get("newParent").asString(""));
    if (method == "item.duplicates")
        return access_->itemDuplicates(ctx, vol);
    if (method == "item.histogram")
        return access_->itemHistogram(
            ctx, vol, args.get("key").asString(),
            args.get("rangeStart").asNumber(0),
            args.get("rangeEnd").asNumber(0), args.get("buckets").asInt(10));
    if (method == "item.aggregate")
        return access_->itemAggregate(ctx, vol, args.get("pipeline"));
    if (method == "item.analyze")
        return access_->itemAnalyze(ctx, vol, args.get("uid").asString());
    if (method == "item.cite")
        return access_->itemCite(ctx, vol, args.get("uid").asString(),
                                 args.get("identifier").asString());
    if (method == "item.exportCitation")
        return access_->itemExportCitation(ctx, vol,
                                           stringArray(args.get("uids")),
                                           args.get("format").asString());
    if (method == "item.rename")
        return access_->itemRename(ctx, vol, args.get("uid").asString(),
                                   args.get("newName").asString());
    if (method == "item.move")
        return access_->itemMove(ctx, vol, args.get("uid").asString(),
                                 args.get("newParent").asString());
    if (method == "item.versions")
        return access_->itemVersions(ctx, vol, args.get("uid").asString());
    if (method == "item.relate")
        return access_->itemRelate(ctx, vol, args.get("uid").asString(),
                                   stringArray(args.get("targets")));
    if (method == "item.unrelate")
        return access_->itemUnrelate(ctx, vol, args.get("uid").asString(),
                                    stringArray(args.get("targets")));
    if (method == "item.related")
        return access_->itemRelated(ctx, vol, args.get("uid").asString());
    if (method == "item.collect")
        return access_->itemCollect(ctx, vol, args.get("uid").asString(),
                                     stringArray(args.get("targets")));
    if (method == "item.uncollect")
        return access_->itemUncollect(ctx, vol, args.get("uid").asString(),
                                      stringArray(args.get("targets")));
    if (method == "item.collection")
        return access_->itemCollection(ctx, vol,
                                        args.get("uid").asString());
    if (method == "item.mkdir")
        return access_->itemPutFolder(ctx, vol,
                                      args.get("parent").asString("0"),
                                      args.get("name").asString());
    if (method == "fsck")
        return access_->fsck(ctx, vol, stringArray(args.get("passes")));
    if (method == "fsinfo") return access_->fsinfo(ctx, vol);
    if (method == "item.extract") {
        Json uidJson = args.get("uids");
        std::vector<std::string> uids;
        if (uidJson.isArray())
            for (const auto& u : uidJson.array())
                if (u.isString()) uids.push_back(u.asString());
        return access_->itemExtract(ctx, vol, args.get("all").asBool(false),
                                    uids);
    }

    if (method == "item.thumb") {
        std::string data;
        bool ok = access_->itemThumb(
            ctx, vol, args.get("uid").asString(),
            [&data](const uint8_t* p, int64_t n) {
                data.append(reinterpret_cast<const char*>(p),
                            static_cast<size_t>(n));
            });
        if (!ok) {
            Json out = Json::makeObject();
            out.set("ok", false);
            return out;
        }
        static crypto::OpenSslCrypto b64;
        return Json(b64.base64Encode(data));
    }
    if (method == "archive.create" || method == "archive.add") {
        Json uidJson = args.get("uids");
        std::vector<std::string> uids;
        if (uidJson.isArray())
            for (const auto& u : uidJson.array())
                if (u.isString()) uids.push_back(u.asString());
        if (method == "archive.create")
            return access_->archiveCreate(
                ctx, vol, args.get("path").asString(), uids,
                args.get("verbose").asBool(false),
                args.get("compress").asBool(false));
        return access_->archiveAdd(
            ctx, vol, args.get("path").asString(), uids,
            args.get("verbose").asBool(false),
            args.get("compress").asBool(false));
    }
    if (method == "archive.toc")
        return access_->archiveToc(ctx, args.get("path").asString());
    if (method == "archive.extract")
        return access_->archiveExtract(ctx, vol, args.get("path").asString(),
                                       args.get("parent").asString("0"));
    if (method == "item.trigger")
        return access_->itemTrigger(ctx, vol,
                                    args.get("handler").asString(),
                                    args.get("event").asString("update"),
                                    args.get("uid").asString());
    if (method == "triggers.report") return access_->triggersReport();
    if (method == "item.thumbs") {
        Json uidJson = args.get("uids");
        std::vector<std::string> uids;
        if (uidJson.isArray())
            for (const auto& u : uidJson.array())
                if (u.isString()) uids.push_back(u.asString());
        return access_->itemThumbs(ctx, vol, args.get("all").asBool(false),
                                   uids);
    }
    throw Error(Errc::Invalid, "unknown method: " + method);
}

void RpcServer::serve() {
    listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) throw Error(Errc::Io, "cannot create socket");
    int one = 1;
    ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    // security plan §4: loopback default; other addresses need explicit
    // configuration and are documented to require TLS.
    std::string bind = bindAddr_.empty() ? "127.0.0.1" : bindAddr_;
    if (::inet_pton(AF_INET, bind.c_str(), &addr.sin_addr) != 1)
        throw Error(Errc::Invalid, "invalid bind address: " + bind);
    if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) !=
        0)
        throw Error(Errc::Io, "cannot bind " + bind + ":" +
                                  std::to_string(port_));
    if (::listen(listenFd_, 16) != 0)
        throw Error(Errc::Io, "cannot listen");

    while (true) {
        int fd = ::accept(listenFd_, nullptr, nullptr);
        if (fd < 0) continue;
        std::string raw;
        while (readMsg(fd, raw)) {
            Json req;
            if (!Json::parse(raw, req)) {
                Json err = Json::makeObject();
                err.set("code", "invalid");
                err.set("message", "malformed JSON");
                sendMsg(fd, err.dump());
                break;
            }
            Json resp = handle(req);
            if (!sendMsg(fd, resp.dump())) break;
        }
        ::close(fd);
    }
}

} // namespace metafs
