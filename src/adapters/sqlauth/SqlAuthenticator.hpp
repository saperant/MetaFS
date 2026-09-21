#pragma once

#include "core/ports/auth/Authenticator.hpp"
#include "core/ports/crypto/CryptoProvider.hpp"
#include "core/ports/db/UserRepository.hpp"

#include <memory>

namespace metafs::auth {

// SQL-backed authenticator: PBKDF2-HMAC-SHA256, 16-byte salt (hex),
// 100 000 iterations, 32-byte key, constant-time verification.
// A future LdapAuthenticator implements the same port (see
// docs/plans/security.md §3).
class SqlAuthenticator : public Authenticator {
public:
    SqlAuthenticator(std::shared_ptr<db::UserRepository> users,
                     std::shared_ptr<crypto::CryptoProvider> crypto);

    AuthResult verify(const std::string& username,
                      const std::string& secret) override;
    std::string hashPassword(const std::string& secret,
                             const std::string& saltHex) override;

    static constexpr int64_t kIterations = 100000;
    static constexpr int64_t kKeyLen = 32;

private:
    std::shared_ptr<db::UserRepository> users_;
    std::shared_ptr<crypto::CryptoProvider> crypto_;
};

} // namespace metafs::auth
