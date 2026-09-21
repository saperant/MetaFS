#pragma once

#include <string>

namespace metafs::auth {

struct AuthResult {
    bool ok = false;
    int64_t userId = 0;
    bool isAdmin = false;
    std::string username;
};

// Authentication port (Clean Architecture). Implementations: SQL user
// database (implemented), LDAP (future) — see docs/plans/security.md.
class Authenticator {
public:
    virtual ~Authenticator() = default;

    virtual AuthResult verify(const std::string& username,
                              const std::string& secret) = 0;

    // Compute the stored password hash (e.g. PBKDF2-HMAC-SHA256).
    virtual std::string hashPassword(const std::string& secret,
                                      const std::string& saltHex) = 0;
};

} // namespace metafs::auth
