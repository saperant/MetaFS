#include "adapters/sqlauth/SqlAuthenticator.hpp"

#include "core/entities/Errors.hpp"

namespace metafs::auth {

namespace {

std::string hexEncode(const std::vector<uint8_t>& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out += digits[b >> 4];
        out += digits[b & 0x0F];
    }
    return out;
}

} // namespace

SqlAuthenticator::SqlAuthenticator(std::shared_ptr<db::UserRepository> users,
                                   std::shared_ptr<crypto::CryptoProvider> crypto)
    : users_(std::move(users)), crypto_(std::move(crypto)) {}

std::string SqlAuthenticator::hashPassword(const std::string& secret,
                                           const std::string& saltHex) {
    auto key = crypto_->pbkdf2(secret, saltHex, kIterations, kKeyLen);
    return hexEncode(key);
}

AuthResult SqlAuthenticator::verify(const std::string& username,
                                    const std::string& secret) {
    AuthResult result;
    auto user = users_->findByName(username);
    if (!user) {
        // burn time anyway to avoid trivially observable user enumeration
        (void)hashPassword(secret, "00000000000000000000000000000000");
        return result;
    }
    if (!user->enabled) return result;
    std::string computed = hashPassword(secret, user->saltHex);
    if (!crypto_->constantTimeEquals(computed, user->hashHex))
        return result;
    result.ok = true;
    result.userId = user->id;
    result.isAdmin = user->admin;
    result.username = user->username;
    return result;
}

} // namespace metafs::auth
