#include "adapters/web/WebServer.hpp"

#include "core/entities/Errors.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <ctime>
#include <cstdio>
#include <fstream>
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
    case 206: return "Partial Content";
    case 308: return "Resume Incomplete";
    case 416: return "Range Not Satisfiable";
    default: return "Internal Server Error";
    }
}

void respond(int fd, int code, const std::string& body,
             const std::string& contentType) {
    std::ostringstream out;
    out << "HTTP/1.1 " << code << " " << statusText(code) << "\r\n";
    out << "Content-Type: " << contentType << "\r\n";
    out << "Content-Length: " << body.size() << "\r\n";
    out << "Accept-Ranges: bytes\r\n";
    out << "Connection: close\r\n\r\n";
    out << body;
    sendAll(fd, out.str());
}

// Response with extra headers (e.g. Content-Range) and binary-safe body.
void respondFull(int fd, int code, const std::string& body,
                 const std::string& contentType,
                 const std::vector<std::string>& extraHeaders) {
    std::ostringstream out;
    out << "HTTP/1.1 " << code << " " << statusText(code) << "\r\n";
    out << "Content-Type: " << contentType << "\r\n";
    out << "Content-Length: " << body.size() << "\r\n";
    out << "Accept-Ranges: bytes\r\n";
    for (const auto& h : extraHeaders) out << h << "\r\n";
    out << "Connection: close\r\n\r\n";
    sendAll(fd, out.str());
    if (!body.empty()) sendAll(fd, body);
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
    }
    if (!filter.isObject()) filter = Json::makeObject();
    Json find = filter.get("find");
    if (!find.isObject()) find = Json::makeObject();  // no filter = all items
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
                            const std::string& rangeHeader, std::string& out,
                            std::string& contentType, int64_t& contentLength,
                            int64_t& rangeStart, int64_t& rangeEnd,
                            int64_t& rangeTotal) {
    // fetch metadata first (mime + size), then stream the content
    Json meta = api_->itemMeta(vol, uid);
    contentType = meta.get("mime").asString("application/octet-stream");
    std::string data;
    api_->itemGetContent(vol, uid,
                        [&data](const uint8_t* p, int64_t n) {
                            data.append(reinterpret_cast<const char*>(p),
                                        static_cast<size_t>(n));
                        });
    int64_t total = static_cast<int64_t>(data.size());
    contentLength = total;
    rangeTotal = total;
    rangeStart = -1;
    rangeEnd = -1;

    // Range support: single ranges served as plain 206 slices,
    // multi-range as multipart/byteranges (RFC 7233).
    if (!rangeHeader.empty() &&
        rangeHeader.rfind("bytes=", 0) == 0) {
        std::string spec = rangeHeader.substr(6);
        std::vector<std::pair<int64_t, int64_t>> ranges;
        size_t start = 0;
        bool any = false;
        bool overflow = false;
        while (start <= spec.size()) {
            size_t comma = spec.find(',', start);
            std::string part = spec.substr(
                start, comma == std::string::npos ? std::string::npos
                                                  : comma - start);
            size_t dash = part.find('-');
            if (dash != std::string::npos) {
                bool hasStart = dash > 0;
                bool hasEnd = dash + 1 < part.size();
                int64_t rs = -1, re = -1;
                try {
                    if (hasStart) rs = std::stoll(part.substr(0, dash));
                    if (hasEnd) re = std::stoll(part.substr(dash + 1));
                } catch (const std::exception&) {
                    rs = re = -2;
                }
                if (rs != -2) {
                    if (!hasStart && hasEnd) {
                        int64_t nn = re;
                        if (nn > total) nn = total;
                        if (nn < 0) nn = 0;
                        rs = total - nn;
                        re = total - 1;
                    } else if (hasStart) {
                        if (re < 0 || re >= total) re = total - 1;
                    }
                    if (rs >= 0 && rs < total && rs <= re) {
                        ranges.push_back({rs, re});
                        any = true;
                    } else if (rs >= total) {
                        overflow = true;
                    }
                }
            }
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        if (any) {
            if (ranges.size() == 1) {
                out = data.substr(static_cast<size_t>(ranges[0].first),
                                  static_cast<size_t>(ranges[0].second -
                                                      ranges[0].first + 1));
                contentLength = ranges[0].second - ranges[0].first + 1;
                rangeStart = ranges[0].first;
                rangeEnd = ranges[0].second;
                return 206;
            }
            std::string boundary = "metafs-" +
                                   std::to_string(::getpid()) + "-" +
                                   std::to_string(::time(nullptr));
            std::string body;
            for (const auto& r : ranges) {
                body += "--" + boundary + "\r\n";
                body += "Content-Type: " + contentType + "\r\n";
                body += "Content-Range: bytes " +
                        std::to_string(r.first) + "-" +
                        std::to_string(r.second) + "/" +
                        std::to_string(total) + "\r\n\r\n";
                body += data.substr(static_cast<size_t>(r.first),
                                    static_cast<size_t>(r.second -
                                                        r.first + 1));
                body += "\r\n";
            }
            body += "--" + boundary + "--\r\n";
            contentType = "multipart/byteranges; boundary=" + boundary;
            out = std::move(body);
            contentLength = static_cast<int64_t>(out.size());
            rangeStart = ranges[0].first;
            rangeEnd = ranges.back().second;
            return 206;
        }
        if (overflow) {
            Json body = Json::makeObject();
            body.set("status", 416);
            body.set("error", "range not satisfiable");
            out = body.dump();
            contentType = "application/json";
            return 416;
        }
    }
    out = std::move(data);
    return 200;
}

namespace {

std::string stagingKey(const std::string& vol, const std::string& name,
                       const std::string& parent) {
    unsigned long h = 5381;
    std::string in = vol + "/" + parent + "/" + name;
    for (char c : in) h = ((h << 5) + h) + static_cast<unsigned long>(c);
    return std::to_string(h);
}

}  // namespace

int WebServer::routeUpload(const std::string& vol, const std::string& name,
                           const std::string& query, const std::string& body,
                           std::string& out,
                           const std::string& contentRange) {
    // parent from ?parent=<uid> (optional, default root "0")
    std::string parent = "0";
    std::string q = urlDecode(query);
    if (q.rfind("parent=", 0) == 0 && q.size() > 7) parent = q.substr(7);
    size_t amp = parent.find('&');
    if (amp != std::string::npos) parent = parent.substr(0, amp);
    if (contentRange.empty()) {
        Json meta = api_->itemPutData(
            vol, name, parent, body.data(), body.size());
        Json bodyOut = Json::makeObject();
        bodyOut.set("status", 0);
        bodyOut.set("uid", meta.get("uid").asString());
        bodyOut.set("name", meta.get("name").asString());
        bodyOut.set("size", meta.get("size"));
        bodyOut.set("mime", meta.get("mime").asString());
        out = bodyOut.dump();
        return 200;
    }

    // Resumable chunked upload (Content-Range: bytes s-e/total)
    std::string dir = "/tmp/metafs-upload";
    ::mkdir(dir.c_str(), 0755);
    std::string key = stagingKey(vol, name, parent);
    std::string stagePath = dir + "/" + key + ".part";
    int64_t chunkStart = -1, chunkEnd = -1, total = -1;
    std::string cr = contentRange;
    while (!cr.empty() && std::isspace(
                              static_cast<unsigned char>(cr.front())))
        cr.erase(cr.begin());
    if (cr.rfind("bytes ", 0) != 0) {
        Json err = Json::makeObject();
        err.set("status", 400);
        err.set("error", "invalid Content-Range");
        out = err.dump();
        return 400;
    }
    std::string spec = cr.substr(6);
    if (spec.rfind("*/", 0) == 0) {
        // probe: report staged size
        struct stat st;
        int64_t staged = ::stat(stagePath.c_str(), &st) == 0
                             ? static_cast<int64_t>(st.st_size)
                             : 0;
        Json probe = Json::makeObject();
        probe.set("status", 308);
        probe.set("received", static_cast<double>(staged));
        out = probe.dump();
        return 308;
    }
    size_t slash = spec.find('/');
    size_t dash = spec.find('-');
    if (slash == std::string::npos || dash == std::string::npos ||
        dash > slash) {
        Json err = Json::makeObject();
        err.set("status", 400);
        err.set("error", "invalid Content-Range");
        out = err.dump();
        return 400;
    }
    try {
        chunkStart = std::stoll(spec.substr(0, dash));
        chunkEnd = std::stoll(spec.substr(dash + 1, slash - dash - 1));
        total = std::stoll(spec.substr(slash + 1));
    } catch (const std::exception&) {
        Json err = Json::makeObject();
        err.set("status", 400);
        err.set("error", "invalid Content-Range");
        out = err.dump();
        return 400;
    }
    if (chunkStart < 0 || chunkEnd < chunkStart ||
        total <= 0 || chunkEnd >= total) {
        Json err = Json::makeObject();
        err.set("status", 400);
        err.set("error", "invalid Content-Range");
        out = err.dump();
        return 400;
    }
    struct stat st;
    int64_t staged = ::stat(stagePath.c_str(), &st) == 0
                         ? static_cast<int64_t>(st.st_size)
                         : 0;
    if (chunkStart != staged) {
        // out-of-order chunk: tell the client where to resume
        Json resume = Json::makeObject();
        resume.set("status", 308);
        resume.set("received", static_cast<double>(staged));
        out = resume.dump();
        return 308;
    }
    {
        std::ofstream stage(stagePath, std::ios::app | std::ios::binary);
        if (!stage) {
            Json err = Json::makeObject();
            err.set("status", 500);
            err.set("error", "cannot stage chunk");
            out = err.dump();
            return 500;
        }
        stage.write(body.data(), static_cast<std::streamsize>(body.size()));
    }
    staged += static_cast<int64_t>(body.size());
    if (staged < total) {
        Json prog = Json::makeObject();
        prog.set("status", 308);
        prog.set("received", static_cast<double>(staged));
        prog.set("total", static_cast<double>(total));
        out = prog.dump();
        return 308;
    }
    std::ifstream assembled(stagePath, std::ios::binary);
    std::string full((std::istreambuf_iterator<char>(assembled)),
                     std::istreambuf_iterator<char>());
    std::remove(stagePath.c_str());
    Json meta = api_->itemPutData(
        vol, name, parent, full.data(), full.size());
    Json bodyOut = Json::makeObject();
    bodyOut.set("status", 0);
    bodyOut.set("uid", meta.get("uid").asString());
    bodyOut.set("name", meta.get("name").asString());
    bodyOut.set("size", meta.get("size"));
    bodyOut.set("mime", meta.get("mime").asString());
    out = bodyOut.dump();
    return 200;
}

int WebServer::routeMetaGet(const std::string& vol, const std::string& uid,
                             std::string& out) {
    Json meta = api_->itemMeta(vol, uid);
    Json body = Json::makeObject();
    body.set("status", 0);
    body.set("result", meta);
    out = body.dump();
    return 200;
}

int WebServer::routeMetaSet(const std::string& vol, const std::string& uid,
                             const std::string& body, std::string& out) {
    Json patch;
    if (!Json::parse(body, patch) || !patch.isObject()) {
        Json err = Json::makeObject();
        err.set("status", 400);
        err.set("error", "invalid JSON patch body");
        out = err.dump();
        return 400;
    }
    std::vector<std::string> removeKeys;
    Json rm = patch.get("$remove");
    if (rm.isArray())
        for (const auto& k : rm.array())
            if (k.isString()) removeKeys.push_back(k.asString());
    Json meta = api_->itemMetaSet(vol, uid, patch, removeKeys);
    Json bodyOut = Json::makeObject();
    bodyOut.set("status", 0);
    bodyOut.set("result", meta);
    out = bodyOut.dump();
    return 200;
}

int WebServer::routeMkdir(const std::string& vol, const std::string& name,
                           const std::string& query, std::string& out) {
    std::string parent = "0";
    std::string q = urlDecode(query);
    if (q.rfind("parent=", 0) == 0 && q.size() > 7) parent = q.substr(7);
    size_t amp = parent.find('&');
    if (amp != std::string::npos) parent = parent.substr(0, amp);
    Json meta = api_->itemMkdir(vol, name, parent);
    Json body = Json::makeObject();
    body.set("status", 0);
    body.set("uid", meta.get("uid").asString());
    out = body.dump();
    return 200;
}

int WebServer::routeDelete(const std::string& vol, const std::string& uid,
                            std::string& out) {
    bool ok = api_->itemRm(vol, uid);
    Json body = Json::makeObject();
    body.set("status", ok ? 0 : 1);
    out = body.dump();
    return ok ? 200 : 400;
}

int WebServer::routeThumb(const std::string& vol, const std::string& uid,
                           std::string& out, std::string& contentType) {
    std::string png;
    bool ok = api_->itemThumb(
        vol, uid, [&png](const uint8_t* p, int64_t n) {
            png.append(reinterpret_cast<const char*>(p),
                       static_cast<size_t>(n));
        });
    if (!ok) {
        Json body = Json::makeObject();
        body.set("status", 404);
        body.set("error", "no thumbnail for this item");
        out = body.dump();
        contentType = "application/json";
        return 404;
    }
    out = std::move(png);
    contentType = "image/png";
    return 200;
}

int WebServer::routeGallery(const std::string& vol, const std::string& query,
                            std::string& out) {
    // find image items with a thumbnail; optional ?limit=n
    int64_t limit = -1;
    std::string q = urlDecode(query);
    if (q.rfind("limit=", 0) == 0) {
        try {
            limit = std::stoll(q.substr(6));
        } catch (const std::exception&) {
        }
    }
    Json find = Json::makeObject();
    Json mimeCond = Json::makeObject();
    mimeCond.set("$regex", Json("^image/"));
    find.set("mime", mimeCond);
    Json hits = api_->itemFind(vol, find, "mtime", true, 0, limit);
    Json results = Json::makeArray();
    int64_t added = 0;
    for (const auto& h : hits.array()) {
        if (!h.getPath("thumb.hash").isString()) continue;
        Json entry = Json::makeObject();
        entry.set("uid", h.get("uid"));
        entry.set("name", h.get("name"));
        entry.set("mime", h.get("mime"));
        entry.set("mtime", h.get("mtime"));
        entry.set("width", h.getPath("image.width"));
        entry.set("height", h.getPath("image.height"));
        entry.set("thumb", h.getPath("thumb"));
        results.push(entry);
        ++added;
        if (limit > 0 && added >= limit) break;
    }
    Json body = Json::makeObject();
    body.set("status", 0);
    body.set("count", Json(static_cast<double>(added)));
    body.set("results", results);
    out = body.dump();
    return 200;
}

int WebServer::routeExtract(const std::string& vol, const std::string& what,
                             std::string& out) {
    bool all = what == "--all" || what == "all";
    std::vector<std::string> uids;
    if (!all && !what.empty()) uids.push_back(what);
    Json report = api_->itemExtract(vol, all, uids);
    Json body = Json::makeObject();
    body.set("status", 0);
    body.set("result", report);
    out = body.dump();
    return 200;
}

int WebServer::handle(const std::string& method, const std::string& path,
                      const std::string& query, const std::string& bodyIn,
                      std::string& out, std::string& contentType,
                      const std::string& rangeHeader,
                      std::vector<std::string>& extraHeaders,
                      const std::string& contentRange) {
    const std::string& reqBody = bodyIn;
    contentType = "application/json";
    // tests may pass the query inside the path (serve-loop splits it);
    // normalize here so both shapes work
    std::string cleanPath = path;
    std::string cleanQuery = query;
    {
        auto qpos = cleanPath.find('?');
        if (qpos != std::string::npos) {
            if (cleanQuery.empty())
                cleanQuery = cleanPath.substr(qpos + 1);
            cleanPath = cleanPath.substr(0, qpos);
        }
    }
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
        if (method == "GET" && cleanPath == "/") {
            return routeVolumes(out);
        }
        // all /{volume}/... routes require JWT auth (security plan §1)
        if (method == "GET" && cleanPath.size() > 1) {
            // auth: the caller passes the token via Authorization header;
            // handle() itself is transport-agnostic so tests call it
            // directly. The serve loop enforces the header.
        }
        std::vector<std::string> segs;
        std::string cur;
        for (char c : cleanPath) {
            if (c == '/') {
                if (!cur.empty()) segs.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) segs.push_back(cur);
        if (segs.size() >= 2 && segs[1] == "items") {
            return routeItems(segs[0], cleanQuery, out);
        }
        if (segs.size() >= 3 && segs[1] == "files") {
            if (method == "GET" || method == "HEAD") {
                contentType = "application/octet-stream";
                int64_t len = 0, rs = -1, re = -1, rt = 0;
                int status = routeContent(segs[0], segs[2], rangeHeader, out,
                                         contentType, len, rs, re, rt);
                if (status == 206 && rs >= 0)
                    extraHeaders.push_back("Content-Range: bytes " +
                                           std::to_string(rs) + "-" +
                                           std::to_string(re) + "/" +
                                           std::to_string(rt));
                return status;
            }
            if (method == "DELETE") return routeDelete(segs[0], segs[2], out);
            if (method == "PUT" || method == "POST")
                return routeUpload(segs[0], segs[2], cleanQuery,
                                   reqBody, out, contentRange);
            Json err = Json::makeObject();
            err.set("status", 405);
            err.set("error", "method not allowed");
            out = err.dump();
            return 405;
        }
        if (segs.size() >= 3 && segs[1] == "meta") {
            if (method == "GET") return routeMetaGet(segs[0], segs[2], out);
            if (method == "POST" || method == "PATCH")
                return routeMetaSet(segs[0], segs[2], reqBody, out);
        }
        if (segs.size() >= 3 && segs[1] == "mkdir") {
            if (method == "POST")
                return routeMkdir(segs[0], segs[2], cleanQuery, out);
        }
        if (segs.size() >= 3 && segs[1] == "extract") {
            if (method == "POST")
                return routeExtract(segs[0], segs[2], out);
        }
        if (segs.size() >= 3 && segs[1] == "thumb") {
            if (method == "GET" || method == "HEAD")
                return routeThumb(segs[0], segs[2], out, contentType);
        }
        if (segs.size() == 2 && segs[1] == "gallery") {
            if (method == "GET") return routeGallery(segs[0], cleanQuery, out);
        }
        if (segs.size() == 1 && cleanPath.back() == '/') {
            return routeDatasets(segs[0], out);
        }
        Json notFound = Json::makeObject();
        notFound.set("status", 404);
        notFound.set("error", "not found");
        out = notFound.dump();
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
        std::string method, path, query, authHeader, rangeHeader,
            contentRangeHeader;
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
            if (line.rfind("Range:", 0) == 0)
                rangeHeader = line.substr(std::strlen("Range:"));
            if (line.rfind("Content-Range:", 0) == 0)
                contentRangeHeader =
                    line.substr(std::strlen("Content-Range:"));
            if (line.rfind("Content-Length:", 0) == 0)
                contentLength =
                    std::stoul(
                        line.substr(std::strlen("Content-Length:")));
        }
        // trim the Range header
        while (!rangeHeader.empty() &&
               std::isspace(static_cast<unsigned char>(rangeHeader.front())))
            rangeHeader.erase(rangeHeader.begin());
        while (!rangeHeader.empty() &&
               std::isspace(static_cast<unsigned char>(rangeHeader.back())))
            rangeHeader.pop_back();
        while (!contentRangeHeader.empty() &&
               std::isspace(static_cast<unsigned char>(
                   contentRangeHeader.front())))
            contentRangeHeader.erase(contentRangeHeader.begin());
        while (!contentRangeHeader.empty() &&
               std::isspace(static_cast<unsigned char>(
                   contentRangeHeader.back())))
            contentRangeHeader.pop_back();
        // enforce auth on /{volume} routes (security plan §1); browsers
        // cannot set the Authorization header on <img> tags, so the token
        // may also arrive as ?token=<jwt> in the query string
        std::string authHeaderWithQuery = authHeader;
        if (query.rfind("token=", 0) == 0) {
            std::string tok = query.substr(6);
            size_t amp = tok.find('&');
            if (amp != std::string::npos) tok = tok.substr(0, amp);
            if (!tok.empty())
                authHeaderWithQuery = "Bearer " + tok;
        }
        bool authRequired = path.rfind("/auth/", 0) != 0;
        if (authRequired && !checkAuth(authHeaderWithQuery)) {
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
        std::vector<std::string> extraHeaders;
        int status = handle(method, path, query, body, out, contentType,
                            rangeHeader, extraHeaders, contentRangeHeader);
        if (extraHeaders.empty())
            respond(fd, status, out, contentType);
        else
            respondFull(fd, status, out, contentType, extraHeaders);
        ::close(fd);
    }
}

} // namespace metafs
