#pragma once

#include "accessapi/IAccessApi.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/usecases/AuthService.hpp"

#include <cstdint>
#include <string>

namespace metafs {

// Network Access API server: TCP, length-prefixed JSON messages
// ({"method": "...", "args": {...}} -> {"code": "ok", "result": ...} or
// {"code": "<errc>", "message": "..."}). Every non-auth call requires a
// valid session token; the token resolves to an AuthContext which the
// AccessService enforces (multi-user, security plan §2).
class RpcServer {
public:
    RpcServer(std::shared_ptr<AccessService> access,
              std::shared_ptr<AuthService> auth, std::string bindAddr,
              uint16_t port);
    ~RpcServer();

    // Blocking serve loop (one client at a time).
    void serve();

    // Handle one request (exposed for tests).
    Json handle(const Json& request);

private:
    Json dispatch(const std::string& method, const Json& args);
    AuthContext requireAuth(const Json& args);

    std::shared_ptr<AccessService> access_;
    std::shared_ptr<AuthService> auth_;
    std::string bindAddr_;
    uint16_t port_;
    int listenFd_ = -1;
};

} // namespace metafs
