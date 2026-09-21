#pragma once

#include "core/entities/Errors.hpp"
#include "core/entities/Json.hpp"
#include "core/usecases/AccessService.hpp"
#include "core/ports/auth/Authenticator.hpp"
#include "core/ports/crypto/CryptoProvider.hpp"
#include "core/ports/db/UserRepository.hpp"

#include <memory>
#include <string>

namespace metafs {

// Authentication use case (network mode): register/login/logout/verify via
// the Authenticator port; sessions persisted through the UserRepository
// port. Local mode: the OS user is the user (see docs/plans/security.md).
class AuthService {
public:
    AuthService(std::shared_ptr<auth::Authenticator> authenticator,
                std::shared_ptr<db::UserRepository> users,
                std::shared_ptr<crypto::CryptoProvider> crypto,
                int64_t sessionTtlSec = 3600);

    Json registerUser(const std::string& username, const std::string& secret,
                     bool admin = false);
    Json login(const std::string& username, const std::string& secret);
    bool logout(const std::string& token);
    Json verify(const std::string& token);

    AuthContext contextFor(const std::string& token);

    static bool validUsername(const std::string& username);

private:
    std::shared_ptr<auth::Authenticator> authenticator_;
    std::shared_ptr<db::UserRepository> users_;
    std::shared_ptr<crypto::CryptoProvider> crypto_;
    int64_t sessionTtlSec_;
};

} // namespace metafs
