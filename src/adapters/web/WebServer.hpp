#pragma once

#include "accessapi/IAccessApi.hpp"
#include "adapters/web/Jwt.hpp"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>

namespace metafs {

// HTTP/1.1 web server (milestone 6) exposing the upstream REST API shape
// (docs/spec/rest-api.md) on top of the Access API, with JWT auth:
//
//   GET  /                       -> volumes
//   GET  /{volume}/               -> datasets
//   GET  /{volume}/items?{find|sort|limit|skip|count}
//   GET  /{volume}/files/{uid}   -> content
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
    int handle(const std::string& method, const std::string& path,
               const std::string& query, const std::string& body,
               std::string& out, std::string& contentType);

private:
    int routeVolumes(std::string& out);
    int routeDatasets(const std::string& vol, std::string& out);
    int routeItems(const std::string& vol, const std::string& query,
                   std::string& out);
    int routeContent(const std::string& vol, const std::string& uid,
                     std::string& out, std::string& contentType);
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
