#pragma once

#include "accessapi/IAccessApi.hpp"
#include "adapters/web/Jwt.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace metafs {

// default empty sink for the optional extraHeaders parameter
inline std::vector<std::string>& noExtraHeaders() {
    static std::vector<std::string> empty;
    return empty;
}

// HTTP/1.1 web server (milestone 6) exposing the upstream REST API shape
// (docs/spec/rest-api.md) on top of the Access API, with JWT auth:
//
//   GET  /                       -> volumes
//   GET  /{volume}/               -> datasets
//   GET  /{volume}/items?{find|sort|limit|skip|count}
//   GET  /{volume}/files/{uid}   -> content (binary stream, Range supported)
//   PUT  /{volume}/files/{name}?parent={uid} -> upload content (raw body)
//   POST /{volume}/files/{name}  -> upload content (raw body, alt)
//   GET  /{volume}/meta/{uid}     -> item metadata
//   POST /{volume}/meta/{uid}     -> patch metadata (JSON body)
//   POST /{volume}/mkdir/{name}?parent={uid} -> create folder
//   POST /{volume}/extract/{uid}|--all      -> run extractors
//   GET  /{volume}/thumb/{uid}     -> thumbnail PNG (lazy generation)
//   GET  /{volume}/gallery?limit=n -> image gallery (thumb.src refs)
//   DELETE /{volume}/files/{uid}  -> trash item
//   POST /auth/login             -> {username, password} -> JWT
//   POST /auth/register
//
// Auth required on all /{volume} routes except /auth/login (security plan).
class WebServer {
public:
    WebServer(AccessApiPtr api, std::string bindAddr, uint16_t port);
    ~WebServer();

    void serve();
    // Handle one request; exposed for tests. Returns HTTP status.
    // rangeHeader: the request's Range header (optional, may be empty).
    // extraHeaders: response headers beyond the defaults (e.g.
    // Content-Range). Also an input for auth tokens in tests.
    // ifUnmodifiedVersion: the request's If-Unmodified-Version header
    // (milestone 7; optimistic concurrency on meta writes, may be empty).
    int handle(const std::string& method, const std::string& path,
               const std::string& query, const std::string& body,
               std::string& out, std::string& contentType,
               const std::string& rangeHeader = "",
               std::vector<std::string>& extraHeaders = noExtraHeaders(),
               const std::string& contentRange = "",
               const std::string& ifUnmodifiedVersion = "");

private:
    int routeVolumes(std::string& out);
    int routeUi(std::string& out, std::string& contentType);
    int routeDatasets(const std::string& vol, std::string& out);
    int routeItems(const std::string& vol, const std::string& query,
                   std::string& out);
    // Streams the item content into out (binary-safe) + sets contentType.
    // On 206, rangeStart/rangeEnd/rangeTotal describe the slice served.
    int routeContent(const std::string& vol, const std::string& uid,
                     const std::string& rangeHeader, std::string& out,
                     std::string& contentType, int64_t& contentLength,
                     int64_t& rangeStart, int64_t& rangeEnd,
                     int64_t& rangeTotal);
    // Raw-body upload; name from the path, parent from ?parent=.
    // With a Content-Range header the body is treated as one chunk of
    // a resumable upload: chunks are staged and assembled into a single
    // itemPutData when the last chunk arrives. "bytes */total" probes
    // report the currently staged offset.
    int routeUpload(const std::string& vol, const std::string& name,
                    const std::string& query, const std::string& body,
                    std::string& out, const std::string& contentRange = "");
    int routeMetaGet(const std::string& vol, const std::string& uid,
                     std::string& out);
    int routeMetaSet(const std::string& vol, const std::string& uid,
                     const std::string& body, std::string& out,
                     const std::string& ifUnmodifiedVersion = "");
    int routeMkdir(const std::string& vol, const std::string& name,
                   const std::string& query, std::string& out);
    int routeDelete(const std::string& vol, const std::string& uid,
                    std::string& out);
    // Related items (milestone 7): GET lists the related items' metadata,
    // POST body {"targets": [uid, ...]} relates, DELETE body {"targets":
    // [uid, ...]} unrelates.
    int routeRelated(const std::string& vol, const std::string& uid,
                     std::string& out);
    int routeRelate(const std::string& vol, const std::string& uid,
                    const std::string& body, std::string& out);
    int routeUnrelate(const std::string& vol, const std::string& uid,
                      const std::string& body, std::string& out);
    // Streams the item's thumbnail PNG (generated lazily) into out.
    int routeThumb(const std::string& vol, const std::string& uid,
                   std::string& out, std::string& contentType);
    // Citation export (milestone 7): GET /{vol}/citation/{uid}?format=
    // bibtex|csl — body is the BibTeX entry (text/plain) or the CSL JSON
    // record (application/json).
    int routeCitation(const std::string& vol, const std::string& uid,
                      const std::string& format, std::string& out,
                      std::string& contentType);
    // Image gallery: find image items with a thumbnail, sorted by mtime.
    // Tag views over REST (US-20): browse the .tags tree
    // (/{vol}/tags and /{vol}/tags/{tag...}) and any path — real,
    // .tags or a configured view path — through the shared resolver
    // (/{vol}/tree/{path...}).
    int routeTags(const std::string& vol,
                  const std::vector<std::string>& tagSegs, std::string& out);
    int routeTree(const std::string& vol,
                  const std::vector<std::string>& pathSegs, std::string& out);
    int routeGallery(const std::string& vol, const std::string& query,
                     std::string& out);
    int routeExtract(const std::string& vol, const std::string& what,
                     std::string& out);
    bool checkAuth(const std::string& authHeader);

    AccessApiPtr api_;
    std::string bindAddr_;
    uint16_t port_;
    Jwt jwt_;
    int listenFd_ = -1;
    // username -> backend session token (per-user re-auth per security plan)
    std::map<std::string, std::string> sessions_;
    std::mutex mu_;
};

} // namespace metafs
