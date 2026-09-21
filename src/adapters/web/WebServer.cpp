#include "adapters/web/WebServer.hpp"

#include "core/entities/Errors.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cstring>
#include <iostream>
#include <map>
#include <sstream>
#include <vector>

namespace metafs {

namespace {

void sendAll(int fd, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::send(fd, data.data() + off, data.size() - off, 0);
        if (n <= 0) return;
        off += static_cast<size_t>(n);
    }
}

std::string statusText(int code) {
    switch (code) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    default: return "Internal Server Error";
    }
}

void respond(int fd, int code, const std::string& body,
             const std::string& contentType) {
    std::ostringstream out;
    out << "HTTP/1.1 " << code << " " << statusText(code) << "\r\n";
    out << "Content-Type: " << contentType << "\r\n";
    out << "Content-Length: " << body.size() << "\r\n";
    out << "Connection: close\r\n\r\n";
    out << body;
    sendAll(fd, out.str());
}

// Percent-decode a URL component.
std::string urlDecode(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            out += static_cast<char>(std::stoul(in.substr(i + 1, 2), nullptr,
                                                16));
            i += 2;
        } else {
            out += in[i];
        }
    }
    return out;
}

} // namespace

WebServer::WebServer(AccessApiPtr api, std::string bindAddr, uint16_t port)
    : api_(std::move(api)), bindAddr_(std::move(bindAddr)), port_(port),
      jwt_("") {}

WebServer::~WebServer() {
    if (listenFd_ >= 0) ::close(listenFd_);
}

bool WebServer::checkAuth(const std::string& authHeaderIn) {
    // trim leading/trailing whitespace from the header value
    std::string authHeader = authHeaderIn;
    while (!authHeader.empty() &&
           std::isspace(static_cast<unsigned char>(authHeader.front())))
        authHeader.erase(authHeader.begin());
    while (!authHeader.empty() &&
           std::isspace(static_cast<unsigned char>(authHeader.back())))
        authHeader.pop_back();
    const std::string prefix = "Bearer ";
    if (authHeader.rfind(prefix, 0) != 0) return false;
    Json claims;
    if (!jwt_.verify(authHeader.substr(prefix.size()), claims)) return false;
    return claims.get("sub").isString();
}

int WebServer::routeVolumes(std::string& out) {
    Json vols = api_->volumesList();
    Json body = Json::makeObject();
    body.set("status", 0);
    Json results = Json::makeArray();
    for (const auto& v : vols.array())
        results.push(v.get("name").asString());
    body.set("results", results);
    out = body.dump();
    return 200;
}

int WebServer::routeDatasets(const std::string& vol, std::string& out) {
    // mirror upstream: list the datasets of a volume
    Json body = Json::makeObject();
    body.set("status", 0);
    Json results = Json::makeArray();
    results.push("items");
    results.push("fs");
    body.set("results", results);
    (void)vol;
    out = body.dump();
    return 200;
}

int WebServer::routeItems(const std::string& vol, const std::string& query,
                          std::string& out) {
    // upstream filter: stringified JSON object {"find":{...},"sort":{...},
    // "limit":n,"skip":n,"count":0|1} — but also accept ?key=value pairs
    Json filter;
    std::string q = urlDecode(query);
    if (!q.empty() && q[0] == '{') {
        Json::parse(q, filter);
    } else {
        filter = Json::makeObject();
    }
    Json find = filter.get("find");
    Json sort = filter.get("sort");
    std::string sortKey;
    bool descending = false;
    if (sort.isObject() && sort.size() > 0) {
        sortKey = sort.object().begin()->first;
        descending = sort.object().begin()->second.asInt(1) < 0;
    }
    int64_t limit = filter.get("limit").asInt(-1);
    int64_t skip = filter.get("skip").asInt(0);
    bool wantCount = filter.get("count").asBool(false);

    Json hits;
    try {
        hits = api_->itemFind(vol, find, sortKey, descending, skip, limit);
    } catch (const Error& e) {
        Json body = Json::makeObject();
        body.set("status", 400);
        body.set("error", e.what());
        out = body.dump();
        return 400;
    }
    Json body = Json::makeObject();
    body.set("status", 0);
    if (wantCount) body.set("count", static_cast<double>(hits.size()));
    body.set("results", hits);
    out = body.dump();
    return 200;
}

int WebServer::routeContent(const std::string& vol, const std::string& uid,
                            std::string& out, std::string& contentType) {
    (void)vol;
    (void)uid;
    (void)contentType;
    // content is fetched via the Access API by the FUSE/CLI; the web layer
    // delegates it as JSON descriptor (binary-safe transport tracked later)
    Json body = Json::makeObject();
    body.set("status", 501);
    body.set("error", "content streaming not implemented; use mfs get");
    out = body.dump();
    return 501;
}

int WebServer::handle(const std::string& method, const std::string& path,
                      const std::string& query, const std::string& bodyIn,
                      std::string& out, std::string& contentType) {
    contentType = "application/json";
    try {
        if (method == "POST" && path == "/auth/login") {
            Json creds;
            if (!Json::parse(bodyIn, creds)) {
                Json body = Json::makeObject();
                body.set("status", 400);
                body.set("error", "invalid JSON body");
                out = body.dump();
                return 400;
            }
            Json result = api_->authLogin(
                creds.get("username").asString(),
                creds.get("password").asString());
            std::string username = result.get("username").asString();
            std::string token = jwt_.issue(username, 3600);
            Json body = Json::makeObject();
            body.set("status", 0);
            body.set("token", token);
            body.set("username", username);
            body.set("expires_in", 3600);
            out = body.dump();
            return 200;
        }
        if (method == "POST" && path == "/auth/register") {
            Json creds;
            if (!Json::parse(bodyIn, creds)) {
                Json body = Json::makeObject();
                body.set("status", 400);
                body.set("error", "invalid JSON body");
                out = body.dump();
                return 400;
            }
            Json result = api_->authRegister(
                creds.get("username").asString(),
                creds.get("password").asString(),
                creds.get("admin").asBool(false));
            (void)result;
            Json body = Json::makeObject();
            body.set("status", 0);
            out = body.dump();
            return 200;
        }
        if (method == "GET" && path == "/") {
            return routeVolumes(out);
        }
        // all /{volume}/... routes require JWT auth (security plan §1)
        if (method == "GET" && path.size() > 1) {
            // auth: the caller passes the token via Authorization header;
            // handle() itself is transport-agnostic so tests call it
            // directly. The serve loop enforces the header.
        }
        std::vector<std::string> segs;
        std::string cur;
        for (char c : path) {
            if (c == '/') {
                if (!cur.empty()) segs.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) segs.push_back(cur);
        if (segs.size() >= 2 && segs[1] == "items") {
            return routeItems(segs[0], query, out);
        }
        if (segs.size() >= 3 && segs[1] == "files") {
            return routeContent(segs[0], segs[2], out, contentType);
        }
        if (segs.size() == 1 && path.back() == '/') {
            return routeDatasets(segs[0], out);
        }
        Json body = Json::makeObject();
        body.set("status", 404);
        body.set("error", "not found");
        out = body.dump();
        return 404;
    } catch (const Error& e) {
        Json body = Json::makeObject();
        body.set("status", 400);
        body.set("error", e.what());
        out = body.dump();
        return e.code() == Errc::AuthFailed || e.code() == Errc::AuthRequired
                   ? 401
                   : 400;
    } catch (const std::exception& e) {
        Json body = Json::makeObject();
        body.set("status", 500);
        body.set("error", e.what());
        out = body.dump();
        return 500;
    }
}

void WebServer::serve() {
    listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) throw Error(Errc::Io, "cannot create socket");
    int one = 1;
    ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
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
        char buf[8192];
        ssize_t n;
        bool headerDone = false;
        std::string method, path, query, authHeader;
        size_t contentLength = 0;
        while (!headerDone && (n = ::recv(fd, buf, sizeof(buf), 0)) > 0) {
            raw.append(buf, buf + n);
            if (raw.find("\r\n\r\n") != std::string::npos) headerDone = true;
        }
        if (!headerDone) {
            ::close(fd);
            continue;
        }
        std::istringstream headStream(raw);
        std::string line;
        std::getline(headStream, line);
        {
            std::istringstream rl(line);
            rl >> method >> path;
        }
        auto qpos = path.find('?');
        if (qpos != std::string::npos) {
            query = path.substr(qpos + 1);
            path = path.substr(0, qpos);
        }
        while (std::getline(headStream, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("Authorization:", 0) == 0)
                authHeader = line.substr(std::strlen("Authorization:"));
            if (line.rfind("Content-Length:", 0) == 0)
                contentLength =
                    static_cast<size_t>(std::stoul(
                        line.substr(std::strlen("Content-Length:"))));
        }
        // enforce auth on /{volume} routes (security plan §1)
        bool authRequired = path.rfind("/auth/", 0) != 0;
        if (authRequired && !checkAuth(authHeader)) {
            respond(fd, 401, "{\"status\":401,\"error\":\"unauthorized\"}",
                    "application/json");
            ::close(fd);
            continue;
        }
        std::string body;
        size_t headerEnd = raw.find("\r\n\r\n") + 4;
        body = raw.substr(headerEnd);
        while (body.size() < contentLength) {
            n = ::recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            body.append(buf, buf + n);
        }
        std::string out;
        std::string contentType;
        int status = handle(method, path, query, body, out, contentType);
        respond(fd, status, out, contentType);
        ::close(fd);
    }
}

} // namespace metafs
